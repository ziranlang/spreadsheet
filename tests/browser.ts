/* Opens a web build in Chromium and prints what it logs, up to a line that says "end".
 *
 *   node browser.ts <folder>/<name> */

import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import { chromium } from "playwright-core";

const [entry] = process.argv.slice(2);
const directory = path.dirname(entry);
const types: Record<string, string> = {
  ".html": "text/html",
  ".js": "text/javascript",
  ".mjs": "text/javascript",
  ".wasm": "application/wasm"
};
const server = http.createServer((request, response) => {
  const file = path.join(directory, path.basename(request.url!.split("?")[0]));
  if (!fs.existsSync(file)) {
    response.writeHead(404).end();
    return;
  }
  response.setHeader(
    "Content-Type",
    types[path.extname(file)] ?? "application/octet-stream"
  );
  fs.createReadStream(file).pipe(response);
});
await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
const { port } = server.address() as { port: number };
const browser = await chromium.launch({
  executablePath: process.env.CHROMIUM ?? "/usr/bin/chromium",
  headless: true,
  args: ["--no-sandbox"]
});
let failed = false;
try {
  const page = await browser.newPage();
  await new Promise<void>((resolve, reject) => {
    setTimeout(() => reject(new Error("The page takes too long")), 120000).unref();
    page.on("pageerror", (error: Error) => reject(error));
    page.on("console", (message) => {
      if (message.type() !== "log") {
        return;
      }
      process.stdout.write(message.text() + "\n");
      if (message.text().split("\n").includes("end")) {
        resolve();
      }
    });
    page.goto(`http://127.0.0.1:${port}/${path.basename(entry)}.html`).catch(reject);
  });
} catch (error) {
  failed = true;
  process.stderr.write(String(error) + "\n");
} finally {
  await browser.close();
  server.close();
}
process.exitCode = failed ? 1 : 0;
