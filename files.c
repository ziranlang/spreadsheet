#include "ods.h"

#include "../zip/archive.h"
#include "../zip/build.h"
#include "../zip/codecs.h"

#include <stdio.h>

/* What the readers and writers of all formats need. */

/* Counts what a small file can ask for again and again. */
bool loader_room(Loader *loader, uint64_t bytes) {
  loader->bytes += bytes;
  if (loader->bytes > WORKBOOK_BYTES) {
    loader->problem = "The document is too large";
    return false;
  }
  return true;
}

bool loader_cell(Loader *loader, Sheet *sheet, int32_t row, int32_t column,
                 const Value *value, Formula *formula, const ArrayPart *part) {
  Workbook *book = loader->book;
  if (row < 0 || column < 0 || row >= WORKBOOK_ROWS || column >= WORKBOOK_COLUMNS) {
    workbook_drop_formula(formula);
    return true;
  }
  if (++loader->cells > WORKBOOK_CELLS) {
    workbook_drop_formula(formula);
    loader->problem = "The document has too many cells";
    return false;
  }
  if (value && value->kind == FORMULA_TEXT && !loader_room(loader, value->length)) {
    workbook_drop_formula(formula);
    return false;
  }
  Cell *cell = workbook_new_cell(book, value, formula, part);
  return cell && workbook_store(book, &sheet->cells, row, column, cell);
}

bool loader_array(Loader *loader, Sheet *sheet, const WorkbookArea *area,
                  Formula *formula) {
  bool good =
      workbook_area_valid(area) &&
      area->bottom - area->top < WORKBOOK_CELLS / (area->right - area->left + 1);
  ArrayPart part = {0, 0, area->bottom - area->top + 1, area->right - area->left + 1};
  for (int32_t row = area->top; good && row <= area->bottom; row++) {
    for (int32_t column = area->left; good && column <= area->right; column++) {
      part.row = row - area->top;
      part.column = column - area->left;
      good = loader_cell(loader, sheet, row, column, NULL,
                         workbook_hold_formula(formula), &part);
    }
  }
  workbook_drop_formula(formula);
  return good;
}

bool loader_name(Loader *loader, const char *name, int32_t home, Formula *formula) {
  Workbook *book = loader->book;
  if (!book->names) {
    book->names = workbook_obtain(book, sizeof *book->names);
    if (book->names) {
      book->names->references = 1;
    }
  }
  Names *names = book->names;
  const char *kept = names ? workbook_text(book, name, strlen(name)) : NULL;
  /* Files seldom hold more than a few names, so the list grows in steps of 64. */
  if (kept && names->count % 64 == 0) {
    Name *items = realloc(names->items, ((size_t)names->count + 64) * sizeof *items);
    names->items = items ? items : names->items;
    kept = items ? kept : NULL;
  }
  if (!kept || !formula || names->count >= 1 << 20) {
    workbook_drop_formula(formula);
    return false;
  }
  Name item = {kept, home, formula};
  names->items[names->count++] = item;
  return true;
}

const char *loader_sheet_name(Loader *loader, const char *name) {
  char made[64];
  const Workbook *book = loader->book;
  if (*name && workbook_find_sheet(book, name, strlen(name)) < 0) {
    return name;
  }
  for (int number = book->sheet_count + 1;; number++) {
    snprintf(made, sizeof made, "Sheet%d", number);
    if (workbook_find_sheet(book, made, strlen(made)) < 0) {
      return workbook_text(loader->book, made, strlen(made));
    }
  }
}

bool loader_paint(Loader *loader, Paints *paints, const WorkbookArea *area,
                  const WorkbookLook *look) {
  /* Everything is plain at first. */
  if (look == &loader->book->plain && !paints->count) {
    return true;
  }
  void *items = paints->items;
  bool room =
      workbook_grow(loader->book, &items, &paints->room, paints->count, sizeof(Paint));
  paints->items = items;
  if (room) {
    Paint paint = {*area, look};
    paints->items[paints->count++] = paint;
  }
  return room;
}

/* Ids mostly rise, so new ones are put at the end. */
static int32_t shared_place(const SharedFormulas *shared, int64_t id) {
  int32_t low = 0, high = shared->count;
  while (low < high) {
    int32_t middle = low + (high - low) / 2;
    if (shared->items[middle].id < id) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

Formula *shared_find(const SharedFormulas *shared, int64_t id) {
  int32_t at = shared_place(shared, id);
  return at < shared->count && shared->items[at].id == id ? shared->items[at].formula
                                                          : NULL;
}

bool shared_add(Loader *loader, SharedFormulas *shared, int64_t id, Formula *formula) {
  void *items = shared->items;
  int32_t at = shared_place(shared, id);
  if (at < shared->count && shared->items[at].id == id) {
    return true;
  }
  bool room = workbook_grow(loader->book, &items, &shared->room, shared->count,
                            sizeof(SharedFormula));
  shared->items = items;
  if (room) {
    SharedFormula item = {id, workbook_hold_formula(formula)};
    memmove(shared->items + at + 1, shared->items + at,
            (size_t)(shared->count - at) * sizeof item);
    shared->items[at] = item;
    shared->count++;
  }
  return room;
}

void shared_drop(SharedFormulas *shared) {
  for (int32_t at = 0; at < shared->count; at++) {
    workbook_drop_formula(shared->items[at].formula);
  }
  free(shared->items);
  memset(shared, 0, sizeof *shared);
}

Formula *loader_formula(Loader *loader, const char *text, size_t length, int32_t row,
                        int32_t column, bool array) {
  Formula *formula =
      workbook_new_formula(loader->book, text, length, row, column, array);
  return formula ? formula
                 : workbook_kept_formula(loader->book, text, length, row, column);
}

const WorkbookLook *look_with_rules(Workbook *book, const void *state,
                                    const WorkbookLook *look) {
  WorkbookLook next = look ? *look : book->plain;
  next.rules = state;
  /* A file with more looks than this loses rules, not cells. */
  return book->look_count < WORKBOOK_LOOKS - 1 ? workbook_keep_look(book, &next) : look;
}

static const char *read_place(const char *text, int32_t *row, int32_t *column) {
  int64_t letters = 0, digits = 0;
  text += *text == '$';
  for (; (*text >= 'A' && *text <= 'Z') || (*text >= 'a' && *text <= 'z'); text++) {
    letters = letters * 26 + (*text & 31);
    if (letters > WORKBOOK_COLUMNS) {
      return NULL;
    }
  }
  text += *text == '$';
  for (; *text >= '0' && *text <= '9'; text++) {
    digits = digits * 10 + *text - '0';
    if (digits > WORKBOOK_ROWS) {
      return NULL;
    }
  }
  *row = (int32_t)digits - 1;
  *column = (int32_t)letters - 1;
  return letters && digits ? text : NULL;
}

bool read_area(const char *text, WorkbookArea *area) {
  const char *rest = text ? read_place(text, &area->top, &area->left) : NULL;
  if (!rest) {
    return false;
  }
  area->bottom = area->top;
  area->right = area->left;
  if (*rest == ':') {
    rest = read_place(rest + 1, &area->bottom, &area->right);
  }
  return rest && !*rest && workbook_area_valid(area);
}

static void put_place(XmlText *out, int32_t row, int32_t column) {
  char text[32], letters[8];
  int count = 0;
  for (int32_t left = column + 1; left; left = (left - 1) / 26) {
    letters[count++] = (char)('A' + (left - 1) % 26);
  }
  int length = 0;
  while (count) {
    text[length++] = letters[--count];
  }
  snprintf(text + length, sizeof text - (size_t)length, "%d", (int)row + 1);
  xml_put(out, text);
}

void put_area(XmlText *out, const WorkbookArea *area) {
  put_place(out, area->top, area->left);
  if (area->top != area->bottom || area->left != area->right) {
    xml_put(out, ":");
    put_place(out, area->bottom, area->right);
  }
}

/* ---------------------------------------------------------------------- packages */

/* What a file may grow to when it is unpacked. */
enum { FILE_LIMIT = 512 * 1024 * 1024 };

/* The ZIP directory is case sensitive. Workbook part names fold ASCII letters
 * (ECMA-376 part 2, 6.2.2.3). Keep the original entries and their order. */
enum { PART_SLOTS = 2 * ZIRAN_ZIP_ENTRY_LIMIT };

struct ZiranZip {
  ZiranZipArchive archive;
  uint16_t parts[PART_SLOTS]; /* Entry index plus one, zero for a free slot. */
};

static unsigned char lower(unsigned char letter) {
  return letter >= 'A' && letter <= 'Z' ? letter + 32 : letter;
}

static size_t part_slot(const char *name) {
  uint32_t hash = 2166136261u;
  while (*name) {
    hash = (hash ^ lower(*name++)) * 16777619u;
  }
  return hash % PART_SLOTS;
}

bool package_start(Package *package, Loader *loader, const unsigned char *bytes,
                   size_t length) {
  memset(package, 0, sizeof *package);
  package->loader = loader;
  package->book = loader->book;
  package->zip = workbook_obtain(loader->book, sizeof *package->zip);
  package->xml = workbook_obtain(loader->book, sizeof *package->xml);
  if (!package->zip || !package->xml) {
    return false;
  }
  if (!ziran_zip_parse_limited(&package->zip->archive, bytes, length, FILE_LIMIT)) {
    loader->problem = "The file is damaged or too large";
    return false;
  }
  struct ZiranZip *zip = package->zip;
  for (size_t i = 0; i < zip->archive.count; i++) {
    size_t slot = part_slot(zip->archive.entries[i].name);
    while (zip->parts[slot]) {
      slot = (slot + 1) % PART_SLOTS;
    }
    zip->parts[slot] = (uint16_t)(i + 1);
  }
  return true;
}

static void package_close(Package *package) {
  if (package->bytes) {
    xml_finish(package->xml);
    free(package->bytes);
    package->bytes = NULL;
  }
}

void package_finish(Package *package) {
  package_close(package);
  if (package->zip) {
    ziran_zip_clear(&package->zip->archive);
  }
  free(package->zip);
  free(package->xml);
}

void put_quoted(XmlText *out, const char *text, size_t length) {
  xml_put(out, "\"");
  for (size_t at = 0; at < length; at++) {
    xml_put_bytes(out, text + at, 1);
    if (text[at] == '"') {
      xml_put(out, "\"");
    }
  }
  xml_put(out, "\"");
}

static int32_t package_find(const Package *package, const char *name) {
  const struct ZiranZip *zip = package->zip;
  name += *name == '/';
  size_t slot = part_slot(name);
  while (zip->parts[slot]) {
    int32_t at = zip->parts[slot] - 1;
    const char *left = zip->archive.entries[at].name, *right = name;
    while (*left && lower(*left) == lower(*right)) {
      left++;
      right++;
    }
    if (!*left && !*right) {
      return at;
    }
    slot = (slot + 1) % PART_SLOTS;
  }
  return -1;
}

bool package_has(const Package *package, const char *name) {
  return package_find(package, name) >= 0;
}

unsigned char *package_read(Package *package, const char *name, size_t *length) {
  int32_t at = package_find(package, name);
  *length = at < 0 ? 0 : package->zip->archive.entries[at].size;
  return at < 0 ? NULL : ziran_zip_read(&package->zip->archive, (size_t)at);
}

bool package_open(Package *package, const char *name, const XmlSpace *spaces) {
  int32_t at = package_find(package, name);
  package_close(package);
  if (at < 0) {
    return false;
  }
  package->length = package->zip->archive.entries[at].size;
  package->bytes = ziran_zip_read(&package->zip->archive, (size_t)at);
  if (!package->bytes) {
    package->loader->problem = "The file is damaged";
    return false;
  }
  xml_start(package->xml, package->bytes, package->length, spaces);
  return xml_next(package->xml) == XML_OPEN;
}

/* ------------------------------------------------------------------ opening and saving
 */

static bool read_file(Loader *loader, const unsigned char *bytes, size_t length) {
  if (length > 2 && bytes[0] == 0x1f && bytes[1] == 0x8b) {
    ZcStatus status = ZC_OK;
    size_t size = 0;
    uint8_t *text = zc_gunzip(bytes, length, FILE_LIMIT, &size, &status);
    bool good = text && workbook_read_gnumeric(loader, (const char *)text, size);
    if (!text) {
      loader->problem =
          status == ZC_LIMIT ? "The file is too large" : "The file is damaged";
    }
    free(text);
    return good;
  }
  if (length > 4 && !memcmp(bytes, "PK", 2)) {
    Package package;
    bool good = package_start(&package, loader, bytes, length);
    if (good) {
      loader->problem = "The file is not a workbook";
      loader->book->xlsx_source = !package_has(&package, "content.xml");
      good = loader->book->xlsx_source ? workbook_read_xlsx(loader, &package)
                                       : workbook_read_ods(loader, &package);
    }
    package_finish(&package);
    return good;
  }
  size_t at = 0;
  while (at < length && (bytes[at] <= ' ' || bytes[at] >= 0xbb)) {
    at++;
  }
  if (at < length && bytes[at] == '<') {
    return workbook_read_gnumeric(loader, (const char *)bytes, length);
  }
  loader->problem = "The file is not a workbook";
  return false;
}

void workbook_start(Workbook *book) {
  workbook_unlink(book);
  book->edits = 0;
  workbook_keep_results(book);
  workbook_start_pivots(book);
  workbook_start_filters(book);
  book->revision = 0;
}

Workbook *workbook_open(const WorkbookHost *host, const unsigned char *bytes,
                        size_t length, const char **problem) {
  Loader loader;
  memset(&loader, 0, sizeof loader);
  loader.book = workbook_create(host);
  Workbook *book = loader.book;
  if (book) {
    workbook_drop_sheet(book, book->sheets[0]);
    book->sheet_count = 0;
    bool good = read_file(&loader, bytes, length) && !book->failed;
    if (good && loader.bindings) {
      restore_table_bindings(&loader);
      good = !book->failed;
    }
    if (good && !book->sheet_count) {
      good = workbook_append_sheet(book, workbook_new_sheet(book, "Sheet1"));
    }
    bool visible = false;
    for (int32_t at = 0; at < book->sheet_count; at++) {
      visible = visible || book->sheets[at]->visible;
    }
    if (good && !visible) {
      book->sheets[0]->visible = true;
    }
    if (!good) {
      workbook_free(book);
      book = NULL;
    } else {
      workbook_start(book);
      if (book->xlsx_source && !xlsx_reproducible(book, bytes, length)) {
        /* The caller can release the input immediately. Retain a private source
         * and share the original sheet state through normal copy-on-write. */
        book->xlsx_blocked = true;
        if (!book->xlsx_omissions && length <= ZIRAN_ZIP_BYTE_LIMIT && length >= 22 &&
            !memcmp(bytes + length - 22, "PK\005\006", 4) && !bytes[length - 2] &&
            !bytes[length - 1]) {
          book->xlsx_bytes = malloc(length);
          if (book->xlsx_bytes) {
            memcpy(book->xlsx_bytes, bytes, length);
            book->xlsx_length = length;
            book->xlsx_baseline = workbook_snapshot(book);
          }
        }
      }
    }
  }
  if (problem) {
    *problem = book             ? NULL
               : loader.problem ? loader.problem
                                : "There is not enough memory";
  }
  return book;
}

unsigned char *workbook_save(Workbook *book, WorkbookFormat format, size_t *length) {
  XmlText text = {NULL, 0, 0, false};
  unsigned char *bytes = NULL;
  *length = 0;
  /* A rejected ChartEx object never reaches the per-format chart writers. */
  if (book->omitted_chart_ex) {
    return NULL;
  }
  if (format == WORKBOOK_XLSX) {
    return workbook_write_xlsx(book, length);
  }
  if (format == WORKBOOK_ODS) {
    workbook_write_ods(book, &bytes, length);
  } else if (workbook_write_gnumeric(book, &text)) {
    bytes = zc_compress(ZC_GZIP, (const uint8_t *)text.text, text.length, 6, length);
  }
  xml_free(&text);
  return bytes;
}

/* ------------------------------------------------------------------- looks and rules
 */

/* Other programs read sheets of this size quickly, so larger ones have to be needed. */
int32_t file_rows(Workbook *book, int32_t at) {
  const Sheet *sheet = book->sheets[at];
  int32_t need, columns, rows = 1 << 20;
  workbook_extent(book, at, &need, &columns);
  if (sheet->looks && sheet->looks->count > 1) {
    int32_t last = sheet->looks->bands[sheet->looks->count - 2].last + 2;
    need = last > need ? last : need;
  }
  if (sheet->rows && sheet->rows->count) {
    int32_t last = sheet->rows->items[sheet->rows->count - 1].last + 1;
    need = last > need ? last : need;
  }
  for (int32_t i = 0; sheet->merges && i < sheet->merges->count; i++) {
    int32_t last = workbook_merge_at(sheet->merges, i)->bottom + 1;
    need = last > need ? last : need;
  }
  while (rows < need) {
    rows *= 2;
  }
  return rows;
}

bool look_regions(Workbook *book, const Looks *looks, int32_t rows, RegionVisit visit,
                  void *state) {
  Paint *open = NULL, *next = NULL;
  int32_t open_count = 0, row = 0;
  int32_t most = 0;
  for (int32_t at = 0; looks && at < looks->count; at++) {
    const Line *line = looks->bands[at].line;
    most = line && line->count > most ? line->count : most;
  }
  if (most) {
    open = workbook_obtain(book, (size_t)most * sizeof *open);
    next = workbook_obtain(book, (size_t)most * sizeof *next);
  }
  for (int32_t at = 0; open && next && at < looks->count; at++) {
    const Line *line = looks->bands[at].line;
    int32_t left = 0, count = 0, old = 0;
    for (int32_t i = 0; line && i < line->count; i++) {
      int32_t bottom = looks->bands[at].last;
      Paint paint = {{row, left, bottom < rows ? bottom : rows - 1, line->runs[i].last},
                     line->runs[i].look};
      left = line->runs[i].last + 1;
      if (!paint.look) {
        continue;
      }
      while (old < open_count && open[old].area.left < paint.area.left) {
        visit(state, &open[old].area, open[old].look);
        old++;
      }
      if (old < open_count && open[old].area.left == paint.area.left) {
        if (open[old].area.right == paint.area.right && open[old].look == paint.look) {
          paint.area.top = open[old].area.top;
        } else {
          visit(state, &open[old].area, open[old].look);
        }
        old++;
      }
      next[count++] = paint;
    }
    while (old < open_count) {
      visit(state, &open[old].area, open[old].look);
      old++;
    }
    Paint *swap = open;
    open = next;
    next = swap;
    open_count = count;
    row = looks->bands[at].last + 1;
  }
  for (int32_t at = 0; at < open_count; at++) {
    visit(state, &open[at].area, open[at].look);
  }
  free(open);
  free(next);
  return !book->failed;
}

/* Reads the next area of a list such as "A1:B2 D4". */
const char *next_area(const char *text, WorkbookArea *area) {
  char part[64];
  while (text && *text) {
    size_t length = strcspn(text, " ");
    bool good = length && length < sizeof part;
    if (good) {
      memcpy(part, text, length);
      part[length] = 0;
    }
    text += length + (text[length] == ' ');
    if (good && read_area(part, area)) {
      return text;
    }
  }
  return NULL;
}

void rules_add(Loader *loader, Rules *rules, int64_t order, const char *areas,
               const XmlText *text) {
  Workbook *book = loader->book;
  void *items = rules->items;
  Rule rule = {order, areas, NULL};
  if (!text->failed && text->length) {
    rule.rules = workbook_text(book, text->text, text->length);
  }
  if (!areas || !rule.rules ||
      !workbook_grow(book, &items, &rules->room, rules->count, sizeof(Rule))) {
    return;
  }
  rules->items = items;
  int32_t at = rules->count++;
  for (; at > 0 && rules->items[at - 1].order > order; at--) {
    rules->items[at] = rules->items[at - 1];
  }
  rules->items[at] = rule;
}

/* Cells next to each other mostly look the same. */
void loader_paint_cell(Loader *loader, Paints *paints, int32_t row, int32_t column,
                       const WorkbookLook *look) {
  Paint *last = paints->count ? &paints->items[paints->count - 1] : NULL;
  if (last && last->look == look && last->area.top == row && last->area.bottom == row &&
      last->area.right == column - 1) {
    last->area.right = column;
    return;
  }
  WorkbookArea area = {row, column, row, column};
  loader_paint(loader, paints, &area, look);
}

/* The rules of a cell are a path of nodes, so that rules over other rules cost little.
 */
typedef struct RuleNode RuleNode;

struct RuleNode {
  const RuleNode *before;
  /* What this becomes with rule number CHILD_RULE. */
  RuleNode *child;
  int32_t rule, child_rule;
};

typedef struct RuleBlock RuleBlock;

struct RuleBlock {
  RuleBlock *next;
  RuleNode nodes[1024];
};

enum { RULE_NODES = 4 * 1024 * 1024, RULE_BYTES = 256 * 1024 * 1024 };

typedef struct {
  Loader *loader;
  Sheet *sheet;
  const Rules *rules;
  RuleNode none;
  RuleBlock *blocks;
  int32_t count, rule;
  /* The text of the node that was asked for last. */
  const RuleNode *built;
  const char *text;
  size_t bytes;
  int32_t *path;
  int32_t path_room;
  bool failed;
} RuleLayer;

/* In the layer of rules nodes stand where cells have their looks. */
static const WorkbookLook *add_rule(Workbook *book, const void *state,
                                    const WorkbookLook *look) {
  RuleLayer *layer = *(RuleLayer *const *)state;
  RuleNode *node = look == &book->plain ? &layer->none : (RuleNode *)look;
  /* A rule applies once to each cell in the union of its ranges (ECMA-376
   * 18.3.1.18 sqref), including overlapping ranges. */
  if (node != &layer->none && node->rule == layer->rule) {
    return look;
  }
  if (node->child && node->child_rule == layer->rule) {
    return (const WorkbookLook *)node->child;
  }
  if (layer->count == RULE_NODES) {
    layer->failed = true;
    return look;
  }
  int32_t place = layer->count % 1024;
  if (!place) {
    RuleBlock *block = workbook_obtain(book, sizeof *block);
    if (!block) {
      return look;
    }
    block->next = layer->blocks;
    layer->blocks = block;
  }
  layer->count++;
  RuleNode *next = &layer->blocks->nodes[place];
  next->before = node;
  next->rule = layer->rule;
  node->child = next;
  node->child_rule = layer->rule;
  return (const WorkbookLook *)next;
}

static const char *rule_text(RuleLayer *layer, const RuleNode *node) {
  static const char check[] = "<gnm:Validation ";
  Workbook *book = layer->loader->book;
  XmlText text = {NULL, 0, 0, false};
  int32_t count = 0;
  bool checked = false;
  for (; node != &layer->none; node = node->before) {
    void *path = layer->path;
    bool room =
        workbook_grow(book, &path, &layer->path_room, count, sizeof *layer->path);
    layer->path = path;
    if (!room) {
      return NULL;
    }
    layer->path[count++] = node->rule;
  }
  while (count-- > 0) {
    const char *rules = layer->rules->items[layer->path[count]].rules;
    /* A cell has one check for what is typed. */
    bool has = strstr(rules, check) != NULL;
    if (!has || !checked) {
      xml_put(&text, rules);
    }
    checked = checked || has;
  }
  layer->bytes += text.length;
  const char *kept = text.failed || layer->bytes > RULE_BYTES
                         ? NULL
                         : workbook_text(book, text.text, text.length);
  xml_free(&text);
  return kept;
}

static void put_rules(void *state, const WorkbookArea *area, const WorkbookLook *look) {
  RuleLayer *layer = state;
  const RuleNode *node = (const RuleNode *)look;
  if (layer->failed) {
    return;
  }
  if (node != layer->built) {
    layer->text = rule_text(layer, node);
    layer->built = node;
  }
  layer->failed =
      !layer->text || !workbook_change_looks(layer->loader->book, &layer->sheet->looks,
                                             area, look_with_rules, layer->text);
}

void loader_looks(Loader *loader, Sheet *sheet, const Paints *paints,
                  const Rules *rules) {
  Workbook *book = loader->book;
  if (paints->count) {
    workbook_paint(book, &sheet->looks, paints->items, paints->count);
  }
  if (!rules->count) {
    return;
  }
  /* A single rule replaces the same field in every covered look, including
   * where its ranges overlap. Avoid building a second sheet of rule nodes. */
  if (rules->count == 1 && strlen(rules->items[0].rules) <= RULE_BYTES) {
    const char *areas = rules->items[0].areas;
    WorkbookArea area;
    while (!book->failed && (areas = next_area(areas, &area))) {
      workbook_change_looks(book, &sheet->looks, &area, look_with_rules,
                            rules->items[0].rules);
    }
    return;
  }
  RuleLayer layer, *state = &layer;
  Looks *places = NULL;
  memset(&layer, 0, sizeof layer);
  layer.loader = loader;
  layer.sheet = sheet;
  layer.rules = rules;
  for (int32_t at = 0; at < rules->count && !layer.failed; at++) {
    const Rule *current = &rules->items[at];
    const Rule *previous = &rules->items[layer.rule];
    /* Some producers split a single priority across thousands of nested
     * ranges. Share its node only for consecutive, identical conditional
     * formats. Formulas have already been rebased to the same origin. */
    if (current->order != previous->order || current->order == INT64_MAX ||
        strcmp(current->rules, previous->rules)) {
      layer.rule = at;
    }
    const char *areas = current->areas;
    WorkbookArea area;
    while (!book->failed && !layer.failed && (areas = next_area(areas, &area))) {
      workbook_change_looks(book, &places, &area, add_rule, &state);
    }
  }
  if (!book->failed && !layer.failed) {
    look_regions(book, places, WORKBOOK_ROWS, put_rules, &layer);
  }
  workbook_drop_looks(places);
  while (layer.blocks) {
    RuleBlock *next = layer.blocks->next;
    free(layer.blocks);
    layer.blocks = next;
  }
  free(layer.path);
  if (layer.failed && !book->failed) {
    loader->problem = "The document has too many rules";
    book->failed = true;
  }
}
