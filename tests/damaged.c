/* Opens broken documents. Nothing may crash, hang or take all memory, and what does
 * open has to work.
 *
 *   damaged <first seed> <cases> <document>...
 *
 * Each case takes one document, breaks its bytes or the XML inside and runs the whole
 * engine over the result. With no cases every document is used as it is. */

#define _POSIX_C_SOURCE 200809L
#include "../../zip/archive.h"
#include "../../zip/build.h"
#include "../../zip/codecs.h"
#include "../store.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
  char *name;
  unsigned char *bytes;
  size_t length;
} Part;

typedef struct {
  const char *path;
  unsigned char *bytes;
  size_t length;
  /* The files of an archive or the text of a .gnumeric file. */
  Part *parts;
  size_t count;
} Sample;

static uint64_t state;
static unsigned long running;
static const char *current = "";

static uint32_t next(uint32_t below) {
  state = state * 6364136223846793005u + 1442695040888963407u;
  return below ? (uint32_t)((state >> 33) % below) : 0;
}

static void slow(int signal) {
  char text[200];
  int length =
      snprintf(text, sizeof text, "case %lu of %s takes too long\n", running, current);
  (void)signal;
  if (write(2, text, (size_t)length) < 0) {
    _exit(4);
  }
  abort();
}

static unsigned char *read_whole(const char *path, size_t *length) {
  FILE *file = fopen(path, "rb");
  unsigned char *bytes = malloc(16u << 20);
  *length = file && bytes ? fread(bytes, 1, 16u << 20, file) : 0;
  if (file) {
    fclose(file);
  }
  return bytes;
}

static void load(Sample *sample, const char *path) {
  memset(sample, 0, sizeof *sample);
  sample->path = path;
  sample->bytes = read_whole(path, &sample->length);
  if (sample->length > 2 && sample->bytes[0] == 0x1f) {
    ZcStatus status;
    sample->parts = calloc(1, sizeof *sample->parts);
    sample->count = 1;
    sample->parts[0].bytes = zc_gunzip(sample->bytes, sample->length, 64u << 20,
                                       &sample->parts[0].length, &status);
    return;
  }
  ZiranZipArchive archive;
  memset(&archive, 0, sizeof archive);
  if (!ziran_zip_parse(&archive, sample->bytes, sample->length)) {
    fprintf(stderr, "%s: %s\n", path, archive.error);
    exit(1);
  }
  sample->parts = calloc(archive.count, sizeof *sample->parts);
  for (size_t at = 0; at < archive.count; at++) {
    if (!archive.entries[at].directory) {
      Part *part = &sample->parts[sample->count++];
      part->name = strdup(archive.entries[at].name);
      part->length = archive.entries[at].size;
      part->bytes = ziran_zip_read(&archive, at);
    }
  }
  ziran_zip_clear(&archive);
}

/* ------------------------------------------------------------------------- damage */

static const char *const words[] = {
    "",
    "0",
    "-1",
    "1",
    "2",
    "255",
    "65536",
    "1048576",
    "16384",
    "16777216",
    "2147483647",
    "2147483648",
    "4294967296",
    "99999999999999999999",
    "-9223372036854775808",
    "1e308",
    "-1e-320",
    "NaN",
    "inf",
    "true",
    "A1",
    "XFD1048576",
    "A1:XFD1048576",
    "1:1048576",
    "A:XFD",
    "ZZZZZZ99999999",
    "=A1",
    "=1/0",
    "of:=[.A1]",
    "of:=[.A1:.XFD1048576]",
    "=SUM(A:XFD)",
    "=((((((((((((((((((((",
    "#REF!",
    "$Sheet1.A1",
    "100%",
    "1000000pt",
    "-5cm",
    "1e30in",
    "&#65;",
    "&bad;",
    "\xff\xfe",
    "rect(1,2,3,4)",
    "../../../../x",
    "rId1",
    "PT99999999999H",
    "9999-99-99",
    "0001-01-01",
    "%s%n",
    "'",
    "[",
    "\"",
    ";;;;;;",
    "[$-F800]",
    "?"
    "?/"
    "?"
    "?",
    "0000000000000000000000000000000000000000000000000000000"};

static void replace(Part *part, size_t from, size_t removed, const void *text,
                    size_t added) {
  unsigned char *bytes = malloc(part->length - removed + added + 1);
  memcpy(bytes, part->bytes, from);
  memcpy(bytes + from, text, added);
  memcpy(bytes + from + added, part->bytes + from + removed,
         part->length - from - removed);
  part->length = part->length - removed + added;
  free(part->bytes);
  part->bytes = bytes;
}

static size_t find(const Part *part, size_t from, unsigned char letter) {
  while (from < part->length && part->bytes[from] != letter) {
    from++;
  }
  return from;
}

/* The end of the element that starts at FROM, or the end of its tag. */
static size_t element_end(const Part *part, size_t from) {
  int depth = 0;
  for (size_t at = from; at < part->length;) {
    size_t end = find(part, at, '>');
    if (end >= part->length) {
      return part->length;
    }
    if (part->bytes[at + 1] == '/') {
      depth--;
    } else if (part->bytes[at + 1] != '?' && part->bytes[end - 1] != '/') {
      depth++;
    }
    if (depth <= 0) {
      return end + 1;
    }
    at = find(part, end, '<');
  }
  return part->length;
}

static void damage(Part *part) {
  if (part->length < 8) {
    return;
  }
  size_t length = part->length;
  size_t at = next((uint32_t)length);
  switch (next(10)) {
  case 0: {
    unsigned char byte = (unsigned char)next(256);
    replace(part, at, 1, &byte, 1);
    break;
  }
  case 1: {
    size_t size = next(next(2) ? 16 : (uint32_t)length);
    replace(part, at, size < length - at ? size : length - at, "", 0);
    break;
  }
  case 2: {
    /* An element that is there again, or many times. */
    size_t from = find(part, at, '<');
    size_t size = from < length ? element_end(part, from) - from : 0;
    size_t times = next(4) ? 1 : 1 + next(200);
    if (size && size * times < 4u << 20) {
      unsigned char *copies = malloc(size * times);
      for (size_t i = 0; i < times; i++) {
        memcpy(copies + i * size, part->bytes + from, size);
      }
      replace(part, from, 0, copies, size * times);
      free(copies);
    }
    break;
  }
  case 3: {
    size_t from = find(part, at, '<');
    if (from < length) {
      replace(part, from, element_end(part, from) - from, "", 0);
    }
    break;
  }
  case 4: {
    /* One element stands inside another. */
    size_t from = find(part, at, '<'), to = find(part, next((uint32_t)length), '>') + 1;
    size_t size = from < length ? element_end(part, from) - from : 0;
    if (size && to <= length) {
      unsigned char *copy = malloc(size);
      memcpy(copy, part->bytes + from, size);
      replace(part, to, 0, copy, size);
      free(copy);
    }
    break;
  }
  case 5: {
    /* A text between two tags. */
    size_t from = find(part, at, '>') + 1, to = find(part, from, '<');
    const char *word = words[next(sizeof words / sizeof *words)];
    if (to < length) {
      replace(part, from, to - from, word, strlen(word));
    }
    break;
  }
  case 6: {
    /* The value of an attribute stands somewhere else. */
    size_t from = find(part, at, '"') + 1, to = find(part, from, '"');
    size_t other = find(part, next((uint32_t)length), '"') + 1;
    size_t end = find(part, other, '"');
    if (to < length && end < length && to - from < 4096) {
      unsigned char *copy = malloc(to - from + 1);
      memcpy(copy, part->bytes + from, to - from);
      size_t size = to - from;
      replace(part, other, end - other, copy, size);
      free(copy);
    }
    break;
  }
  default: {
    /* Most cases: another value for an attribute. */
    size_t from = find(part, at, '=') + 2;
    size_t to = from < length ? find(part, from, '"') : length;
    const char *word = words[next(sizeof words / sizeof *words)];
    if (to < length && part->bytes[from - 1] == '"') {
      replace(part, from, to - from, word, strlen(word));
    }
  }
  }
}

/* -------------------------------------------------------------------------- the use */

static double clock_of(void *unused) {
  (void)unused;
  return 46379.5;
}

static void use(Workbook *book) {
  int32_t sheets = workbook_sheet_count(book);
  for (int32_t sheet = 0; sheet < sheets && sheet < 8; sheet++) {
    int32_t rows, columns;
    workbook_extent(book, sheet, &rows, &columns);
    for (int32_t row = 0; row < rows && row < 60; row++) {
      for (int32_t column = 0; column < columns && column < 20; column++) {
        size_t length;
        workbook_cell_text(book, sheet, row, column, &length);
        workbook_cell_display(book, sheet, row, column, &length);
        workbook_ink(book, sheet, row, column);
        workbook_look(book, sheet, row, column);
      }
    }
    for (int32_t at = 0; at < workbook_object_count(book, sheet) && at < 40; at++) {
      const WorkbookObject *object = workbook_object(book, sheet, at);
      double box[4];
      workbook_object_box(book, sheet, object, box);
      workbook_chart_free(workbook_chart(book, object));
    }
  }
  WorkbookStep *step = workbook_snapshot(book);
  WorkbookArea area = {0, 0, 9, 9};
  int32_t sheet = (int32_t)next((uint32_t)sheets);
  WorkbookClip *clip = workbook_copy(book, sheet, &area);
  workbook_set_cell(book, sheet, 2, 2, "=SUM(A1:B9)", 11);
  workbook_insert(book, sheet, true, 1, 2);
  workbook_delete(book, sheet, false, 1, 1);
  if (clip) {
    workbook_paste(book, sheet, 4, 3, clip);
  }
  workbook_calculate(book);
  if (step) {
    workbook_restore(book, step);
    workbook_step_free(book, step);
  }
  workbook_clip_free(clip);
}

/* DAMAGED_OUT=name keeps the documents of a case to look at. */
static void keep(const char *end, const unsigned char *bytes, size_t length) {
  const char *name = getenv("DAMAGED_OUT");
  if (name) {
    char path[512];
    snprintf(path, sizeof path, "%s%s", name, end);
    FILE *file = fopen(path, "wb");
    if (file) {
      fwrite(bytes, 1, length, file);
      fclose(file);
    }
  }
}

static void open_and_use(unsigned char *bytes, size_t length, bool must) {
  keep("", bytes, length);
  WorkbookHost host = {NULL, clock_of, NULL, NULL, NULL};
  const char *problem = NULL;
  Workbook *book = workbook_open(&host, bytes, length, &problem);
  if (!book && !problem) {
    fprintf(stderr, "case %lu of %s gives no reason\n", running, current);
    abort();
  }
  free(bytes);
  if (must) {
    printf("%s\n", book ? "opened" : problem);
  }
  if (book) {
    use(book);
    for (int format = 0; format < 2; format++) {
      size_t size;
      unsigned char *saved = workbook_save(book, (WorkbookFormat)format, &size);
      keep(format ? ".ods" : ".gnumeric", saved, saved ? size : 0);
      Workbook *again = saved ? workbook_open(&host, saved, size, &problem) : NULL;
      if (saved && !again) {
        fprintf(stderr, "case %lu of %s: the saved copy doesn't open: %s\n", running,
                current, problem);
        abort();
      }
      free(saved);
      workbook_free(again);
    }
    workbook_free(book);
  }
}

static void run(const Sample *sample) {
  unsigned char *bytes = NULL;
  size_t length = 0;
  bool raw = !next(12);
  if (raw) {
    Part whole = {NULL, malloc(sample->length + 1), sample->length};
    memcpy(whole.bytes, sample->bytes, sample->length);
    for (uint32_t left = 1 + next(6); left; left--) {
      size_t at = next((uint32_t)whole.length);
      unsigned char byte = (unsigned char)next(256);
      if (next(8)) {
        replace(&whole, at, 1, &byte, 1);
      } else {
        replace(&whole, at, next((uint32_t)(whole.length - at)), "", 0);
      }
      if (!whole.length) {
        break;
      }
    }
    bytes = whole.bytes;
    length = whole.length;
  } else {
    ZiranZipBuild build;
    memset(&build, 0, sizeof build);
    size_t chosen = next((uint32_t)sample->count);
    /* The tables and looks are the largest part of a reader. */
    if (next(3)) {
      for (size_t at = 0; at < sample->count; at++) {
        const char *name = sample->parts[at].name;
        if (name && (strstr(name, "sheet1.xml") || !strcmp(name, "content.xml")) &&
            next(2)) {
          chosen = at;
        }
      }
    }
    for (size_t at = 0; at < sample->count; at++) {
      Part part = sample->parts[at];
      part.bytes = malloc(part.length + 1);
      memcpy(part.bytes, sample->parts[at].bytes, part.length);
      if (at == chosen) {
        for (uint32_t left = 1 + next(next(3) ? 3 : 30); left; left--) {
          damage(&part);
        }
      }
      if (sample->count == 1) {
        bytes = part.bytes;
        length = part.length;
      } else {
        ziran_zip_add(&build, part.name, part.bytes, part.length, 1);
        free(part.bytes);
      }
    }
    if (sample->count > 1) {
      bytes = ziran_zip_build(&build, &length);
    }
  }
  if (raw) {
    /* The same bytes as text. */
    size_t size;
    char *text = workbook_decode_text(bytes, length, &size);
    if (text) {
      workbook_find_separator(text, size);
    }
    free(text);
  }
  open_and_use(bytes, length, false);
}

int main(int count, char **arguments) {
  unsigned long first = strtoul(arguments[1], NULL, 10);
  unsigned long cases = strtoul(arguments[2], NULL, 10);
  int samples = count - 3;
  Sample *loaded = calloc((size_t)samples, sizeof *loaded);
  if (!cases) {
    for (int at = 0; at < samples; at++) {
      size_t length;
      unsigned char *bytes = read_whole(arguments[3 + at], &length);
      current = arguments[3 + at];
      open_and_use(bytes, length, true);
    }
    free(loaded);
    return 0;
  }
  double longest = 0;
  unsigned long slowest = 0;
  for (int at = 0; at < samples; at++) {
    load(&loaded[at], arguments[3 + at]);
  }
  signal(SIGALRM, slow);
  for (running = first; running < first + cases; running++) {
    state = running * 0x9e3779b97f4a7c15u + 1;
    next(1);
    const Sample *sample = &loaded[next((uint32_t)samples)];
    current = sample->path;
    clock_t start = clock();
    alarm(20);
    run(sample);
    alarm(0);
    double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
    if (seconds > longest) {
      longest = seconds;
      slowest = running;
    }
  }
  for (int at = 0; at < samples; at++) {
    for (size_t part = 0; part < loaded[at].count; part++) {
      free(loaded[at].parts[part].name);
      free(loaded[at].parts[part].bytes);
    }
    free(loaded[at].parts);
    free(loaded[at].bytes);
  }
  free(loaded);
  printf("%lu broken documents, the slowest is case %lu with %.2f s\n", cases, slowest,
         longest);
  return 0;
}
