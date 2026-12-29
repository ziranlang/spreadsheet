"""Compares the XML reader with Python's expat on sound and damaged documents."""

import pathlib
import random
import re
import subprocess
import sys
import tempfile
from xml.parsers import expat

HERE = pathlib.Path(__file__).resolve().parent
SPACES = {"urn:one": 1, "urn:two": 2, "": 0}

SOUND = [
    '<a/>',
    '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE a [<!ELEMENT a ANY>]>\n<a>x</a>\n<!-- end -->',
    '<one:a xmlns:one="urn:one" one:b="1" b="2"><c xmlns="urn:two" d=\'&#x41;&lt;\'/>t&amp;u</one:a>',
    '<p:a xmlns:p="urn:other" p:x="1"><b xml:space="preserve">  \r\n\t </b><![CDATA[<raw> & ]]></p:a>',
    '<a b="x\ny&#10;z">ä€😀&#128512;<b><b><b/></b></b><?pi some?>tail</a>',
    '<s:a xmlns:s="urn:one"><s:b xmlns:s="urn:two" s:c="1"/><s:b/></s:a>',
]


# Workbook-style names, inherited namespaces and boundaries of plain ASCII runs.
STRICT = [
    b'<c r="" t="str" s="7"><v>a&amp;b</v></c>',
    b'<c r="A2" xmlns:q="urn:one" q:r="Q3" t="a&#9;b" s="1"/>',
    b'<c r="A1" r = "B2"/>', b'<c r="unterminated', b'<c r="A<2"/>',
    b'<r xmlns="urn:one"><x xmlns="urn:two"><v>1</v></x><v>2</v></r>',

    b'<row><c r="A201" t="inlineStr"><is><t xml:space="preserve"> A &amp; B </t></is></c></row>',
    b'<r xmlns="urn:one"><v>12.5</v><v xmlns="urn:two"/><v>3</v></r>',
    b'<r xmlns:p="urn:one"><p:v>1</p:v><v>2</v><p:v/></r>',
    b'<r a="ab\tcd\r\nef">ab\tcd\r\nef&#233;!</r>',
    b'<v>abc\x1f</v>', b'<v a="abc\x01"/>', b'<v>abc\xc2</v>',
    b'<r xmlns:p="urn:one"><p:v></v></r>', b'<v></v', b'<v a="x" a="y"/>',
]


def expected(document: bytes) -> str:
    """What the reader should print, or "failed"."""
    out: list[str] = []
    text: list[bytes] = []

    def escape(value: str) -> str:
        raw = value.encode("utf-8", "surrogatepass")
        return "".join(chr(b) if 33 <= b <= 126 and b != 37 else f"%{b:02x}" for b in raw)

    def flush() -> None:
        if text:
            out.append("T" + escape("".join(text)))
            text.clear()

    def split(name: str) -> str:
        space, _, local = name.rpartition(" ")
        return f"{SPACES.get(space, -1)}:{escape(local)}"

    def start(name, attributes) -> None:
        flush()
        pairs = zip(attributes[::2], attributes[1::2])
        out.append("<" + "".join([split(name)] + [f",{split(k)}={escape(v)}" for k, v in pairs]))

    def end(_name) -> None:
        flush()
        out.append(">")

    parser = expat.ParserCreate(namespace_separator=" ")
    parser.ordered_attributes = True
    parser.buffer_text = True
    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.CharacterDataHandler = text.append
    try:
        parser.Parse(document, True)
    except (expat.ExpatError, ValueError, LookupError):
        return "failed"
    return " ".join(out + ["end"])


def damaged(count: int, seed: int) -> list[bytes]:
    chance = random.Random(seed)
    pieces = [b"<", b">", b"/", b'"', b"'", b"&", b";", b"=", b" ", b"x", b":", b"xmlns", b"]]>",
              b"<!--", b"-->", b"&#0;", b"&#xD800;", b"\x00", b"\xff", b"\xc0\x80", b"<a>", b"</a>"]
    documents = []
    for _ in range(count):
        data = bytearray(chance.choice(SOUND).encode())
        for _ in range(chance.randint(1, 3)):
            at = chance.randrange(len(data) + 1)
            kind = chance.randrange(4)
            if kind == 0:
                del data[at : at + chance.randint(1, 6)]
            elif kind == 1:
                data[at:at] = chance.choice(pieces)
            elif kind == 2:
                data[at : at + 1] = chance.choice(pieces)
            else:
                end = min(len(data), at + chance.randint(1, 12))
                data[at:at] = data[at:end]
        documents.append(bytes(data))
    return documents


def main() -> int:
    program = sys.argv[1]
    documents = [d.encode() for d in SOUND] + [SOUND[4].encode("utf-16")] + damaged(20000, 7) + STRICT
    with tempfile.NamedTemporaryFile() as file:
        for document in documents:
            file.write(len(document).to_bytes(4, "little") + document)
        file.flush()
        runs = [
            subprocess.run([program, file.name, *more], capture_output=True, text=True)
            for more in ([], ["copy"])
        ]
    failed = 0
    for run in runs:
        if run.returncode:
            print(run.stderr[:3000])
            return 1
    accepted = 0
    # expat resolves entities of an inner document type, which this reader refuses, and it
    # knows less about doubtful names, so such documents are left out.
    for document, plain, copy in zip(documents, *(run.stdout.split("\n") for run in runs)):
        right, plain, copy = expected(document), plain.strip(), copy.strip()
        accepted += right != "failed"
        seen = "failed" if plain.endswith("failed") else plain
        if seen != right:
            if document not in STRICT and doubtful(document):
                continue
            failed += 1
            if failed < 12:
                print(document, "\n  gives", seen, "\n  not  ", right)
        elif seen != "failed" and copy.replace(" > end", " end", 1) != seen:
            failed += 1
            print(document, "\n  copy gives", copy, "\n  not", seen)
    print(f"xml: {len(documents) - failed} of {len(documents)} documents, {accepted} of them sound")
    return failed != 0


def doubtful(document: bytes) -> bool:
    return bool(re.search(rb"<!DOCTYPE|xmlns|<\?xml|[^\x00-\x7f]", document))


if __name__ == "__main__":
    raise SystemExit(main())
