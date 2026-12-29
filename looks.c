#include "store.h"

/* How cells look and how wide and high they are. Looks are stored as bands of rows
 * that look the same, each with runs of columns, so a colored column costs as much
 * as a colored cell. */

/* --------------------------------------------------------------------------- texts */

static uint32_t hash_bytes(uint32_t hash, const void *data, size_t length) {
  const unsigned char *bytes = data;
  /* FNV-1a, http://www.isthe.com/chongo/tech/comp/fnv/. */
  for (size_t at = 0; at < length; at++) {
    hash = (hash ^ bytes[at]) * 16777619u;
  }
  return hash;
}

const char *workbook_text(Workbook *book, const char *text, size_t length) {
  Texts *texts = &book->texts;
  if (texts->count * 2 >= texts->room) {
    int32_t room = texts->room ? texts->room * 2 : 32;
    const char **items = workbook_obtain(book, (size_t)room * sizeof *items);
    if (!items) {
      return NULL;
    }
    for (int32_t at = 0; at < texts->room; at++) {
      const char *item = texts->items[at];
      if (item) {
        uint32_t place = hash_bytes(2166136261u, item, strlen(item));
        while (items[place & (uint32_t)(room - 1)]) {
          place++;
        }
        items[place & (uint32_t)(room - 1)] = item;
      }
    }
    free(texts->items);
    texts->items = items;
    texts->room = room;
  }
  uint32_t mask = (uint32_t)texts->room - 1;
  uint32_t place = hash_bytes(2166136261u, text, length);
  for (; texts->items[place & mask]; place++) {
    const char *item = texts->items[place & mask];
    if (!strncmp(item, text, length) && !item[length]) {
      return item;
    }
  }
  char *copy = workbook_obtain(book, length + 1);
  if (copy) {
    memcpy(copy, text, length);
    texts->items[place & mask] = copy;
    texts->count++;
  }
  return copy;
}

/* ------------------------------------------------------------------- table of looks */

bool workbook_same_look(const WorkbookLook *a, const WorkbookLook *b) {
  if (a == b) {
    return true;
  }
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (a->borders[side].style != b->borders[side].style ||
        a->borders[side].color != b->borders[side].color) {
      return false;
    }
  }
  return same_text(a->format, b->format) && same_text(a->font, b->font) &&
         same_text(a->rules, b->rules) && a->pattern_color == b->pattern_color &&
         a->shrink == b->shrink && a->size == b->size && a->ink == b->ink &&
         a->fill == b->fill && a->has_ink == b->has_ink && a->has_fill == b->has_fill &&
         a->bold == b->bold && a->italic == b->italic && a->strike == b->strike &&
         a->wrap == b->wrap && a->unlocked == b->unlocked && a->hidden == b->hidden &&
         a->underline == b->underline && a->pattern == b->pattern &&
         a->script == b->script && a->align == b->align && a->vertical == b->vertical &&
         a->indent == b->indent && a->rotation == b->rotation;
}

static uint32_t hash_look(const WorkbookLook *look) {
  uint32_t hash = hash_bytes(2166136261u, look->format, strlen(look->format));
  int32_t parts[] = {(int32_t)(look->size * 16),
                     (int32_t)look->ink,
                     (int32_t)look->fill,
                     look->align | look->vertical << 8 | look->pattern << 16,
                     look->bold | look->italic << 1 | look->strike << 2 |
                         look->wrap << 3 | look->unlocked << 4 | look->hidden << 5 |
                         look->has_ink << 6 | look->has_fill << 7 | look->shrink << 12 |
                         look->underline << 8 | (look->script + 1) << 16,
                     look->indent,
                     look->rotation};
  hash = hash_bytes(hash, look->font, strlen(look->font));
  hash = hash_bytes(hash, parts, sizeof parts);
  if (look->rules) {
    hash = hash_bytes(hash, look->rules, strlen(look->rules));
  }
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    hash = (hash ^ look->borders[side].style) * 16777619u;
    hash = (hash ^ look->borders[side].color) * 16777619u;
  }
  return hash;
}

const WorkbookLook *workbook_keep_look(Workbook *book, const WorkbookLook *wanted) {
  /* The colors of lines and areas that are not there tell nothing apart. */
  WorkbookLook own = *wanted;
  const WorkbookLook *look = &own;
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (!own.borders[side].style) {
      own.borders[side].color = book->plain.borders[side].color;
    }
  }
  if (!own.has_fill) {
    own.fill = book->plain.fill;
    own.pattern_color = book->plain.pattern_color;
  }
  if (workbook_same_look(look, &book->plain)) {
    return &book->plain;
  }
  KeptLook **head = &book->looks[hash_look(look) % LOOK_LISTS];
  for (const KeptLook *kept = *head; kept; kept = kept->next) {
    if (workbook_same_look(&kept->look, look)) {
      return &kept->look;
    }
  }
  if (book->look_count >= WORKBOOK_LOOKS) {
    book->failed = true;
    return NULL;
  }
  KeptLook *kept = workbook_obtain(book, sizeof *kept);
  if (!kept) {
    return NULL;
  }
  kept->look = *look;
  kept->look.format = workbook_text(book, look->format, strlen(look->format));
  kept->look.font = workbook_text(book, look->font, strlen(look->font));
  if (look->rules) {
    kept->look.rules = workbook_text(book, look->rules, strlen(look->rules));
  }
  if (!kept->look.format || !kept->look.font || (look->rules && !kept->look.rules)) {
    free(kept);
    return NULL;
  }
  kept->next = *head;
  *head = kept;
  book->look_count++;
  return &kept->look;
}

/* --------------------------------------------------------------------------- bands */

static void drop_line(Line *line) {
  if (line && --line->references == 0) {
    free(line->runs);
    free(line);
  }
}

Looks *workbook_hold_looks(Looks *looks) {
  if (looks) {
    looks->references++;
  }
  return looks;
}

void workbook_drop_looks(Looks *looks) {
  if (looks && --looks->references == 0) {
    for (int32_t at = 0; at < looks->count; at++) {
      drop_line(looks->bands[at].line);
    }
    free(looks->bands);
    free(looks);
  }
}

static int32_t band_at(const Looks *looks, int32_t row) {
  int32_t low = 0, high = looks->count - 1;
  while (low < high) {
    int32_t middle = low + (high - low) / 2;
    if (looks->bands[middle].last < row) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

static const WorkbookLook *line_look(const Line *line, int32_t column) {
  int32_t low = 0, high = line ? line->count - 1 : -1;
  if (high < 0) {
    return NULL;
  }
  while (low < high) {
    int32_t middle = low + (high - low) / 2;
    if (line->runs[middle].last < column) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return line->runs[low].last >= column ? line->runs[low].look : NULL;
}

const WorkbookLook *workbook_look_at(const Looks *looks, int32_t row, int32_t column) {
  return looks && looks->count
             ? line_look(looks->bands[band_at(looks, row)].line, column)
             : NULL;
}

static bool same_line(const Line *left, const Line *right) {
  if (left == right) {
    return true;
  }
  if (!left || !right || left->count != right->count) {
    return false;
  }
  for (int32_t at = 0; at < left->count; at++) {
    if (left->runs[at].last != right->runs[at].last ||
        left->runs[at].look != right->runs[at].look) {
      return false;
    }
  }
  return true;
}

static Line *hold_line(Line *line) {
  if (line) {
    line->references++;
  }
  return line;
}

/* Adds rows up to LAST and takes LINE over. */
static bool add_band(Workbook *book, Looks *looks, int32_t last, Line *line) {
  if (looks->count && same_line(looks->bands[looks->count - 1].line, line)) {
    looks->bands[looks->count - 1].last = last;
    drop_line(line);
    return true;
  }
  void *bands = looks->bands;
  bool room = workbook_grow(book, &bands, &looks->room, looks->count, sizeof(Band));
  looks->bands = bands;
  if (!room) {
    drop_line(line);
    return false;
  }
  /* Alternating formatted and plain rows can share one immutable line. */
  if (line && looks->count >= 2) {
    Line *earlier = looks->bands[looks->count - 2].line;
    if (line != earlier && same_line(line, earlier)) {
      drop_line(line);
      line = hold_line(earlier);
    }
  }
  looks->bands[looks->count].last = last;
  looks->bands[looks->count++].line = line;
  return true;
}

static Line *new_line(Workbook *book, int32_t room) {
  Line *line = workbook_obtain(book, sizeof *line);
  if (line) {
    line->references = 1;
    line->runs = workbook_obtain(book, (size_t)room * sizeof(Run));
    if (!line->runs) {
      free(line);
      return NULL;
    }
  }
  return line;
}

static void add_run(Line *line, int32_t last, const WorkbookLook *look) {
  if (line->count && line->runs[line->count - 1].look == look) {
    line->runs[line->count - 1].last = last;
  } else if (!line->count || line->runs[line->count - 1].last < last) {
    line->runs[line->count].last = last;
    line->runs[line->count++].look = look;
  }
}

/* A line without looks is stored as NULL. */
static Line *finish_line(Line *line) {
  if (line->count == 0 || (line->count == 1 && !line->runs[0].look)) {
    drop_line(line);
    return NULL;
  }
  return line;
}

typedef struct {
  const WorkbookLook *before, *after;
} Changed;

/* Equal looks stay equal, so the last few answers are kept. */
typedef struct {
  LookChange change;
  const void *state;
  Changed known[8];
  int next;
} Changes;

static const WorkbookLook *change_look(Workbook *book, Changes *changes,
                                       const WorkbookLook *look) {
  const WorkbookLook *before = look ? look : &book->plain;
  for (int at = 0; at < 8; at++) {
    if (changes->known[at].before == before) {
      return changes->known[at].after;
    }
  }
  const WorkbookLook *after = changes->change(book, changes->state, before);
  after = after == &book->plain ? NULL : after;
  changes->known[changes->next].before = before;
  changes->known[changes->next].after = after;
  changes->next = (changes->next + 1) % 8;
  return after;
}

static bool change_line(Workbook *book, const Line *old, int32_t left, int32_t right,
                        Changes *changes, Line **out) {
  Line *line = new_line(book, (old ? old->count : 1) + 3);
  if (!line) {
    return false;
  }
  int32_t from = 0;
  int32_t count = old ? old->count : 1;
  for (int32_t at = 0; at < count; at++) {
    int32_t last = old ? old->runs[at].last : WORKBOOK_COLUMNS - 1;
    const WorkbookLook *look = old ? old->runs[at].look : NULL;
    if (from < left) {
      add_run(line, last < left - 1 ? last : left - 1, look);
    }
    if (last >= left && from <= right) {
      add_run(line, last < right ? last : right, change_look(book, changes, look));
    }
    if (last > right) {
      add_run(line, last, look);
    }
    from = last + 1;
  }
  *out = finish_line(line);
  return !book->failed;
}

/* The same when nobody else holds the looks: only the bands of these rows move. */
static bool change_bands(Workbook *book, Looks *looks, const WorkbookArea *area,
                         Changes *changes) {
  int32_t first = band_at(looks, area->top), end = band_at(looks, area->bottom) + 1;
  int32_t from = first ? looks->bands[first - 1].last + 1 : 0;
  Looks part;
  memset(&part, 0, sizeof part);
  /* Neighbours can become equal, so they are looked at again. */
  bool good = !first ||
              add_band(book, &part, from - 1, hold_line(looks->bands[first - 1].line));
  for (int32_t at = first; at < end && good; at++) {
    int32_t last = looks->bands[at].last;
    Line *line = looks->bands[at].line, *changed = NULL;
    if (from < area->top) {
      good = add_band(book, &part, area->top - 1, hold_line(line));
    }
    good = good &&
           change_line(book, line, area->left, area->right, changes, &changed) &&
           add_band(book, &part, last < area->bottom ? last : area->bottom, changed);
    if (good && last > area->bottom) {
      good = add_band(book, &part, last, hold_line(line));
    }
    from = last + 1;
  }
  if (good && end < looks->count) {
    good = add_band(book, &part, looks->bands[end].last,
                    hold_line(looks->bands[end].line));
    end++;
  }
  first -= first > 0;
  int32_t rest = looks->count - end, count = first + part.count + rest;
  void *bands = looks->bands;
  while (good && looks->room < count) {
    good = workbook_grow(book, &bands, &looks->room, looks->room, sizeof(Band));
  }
  looks->bands = bands;
  if (good) {
    for (int32_t at = first; at < end; at++) {
      drop_line(looks->bands[at].line);
    }
    memmove(looks->bands + first + part.count, looks->bands + end,
            (size_t)rest * sizeof(Band));
    memcpy(looks->bands + first, part.bands, (size_t)part.count * sizeof(Band));
    looks->count = count;
  } else {
    for (int32_t at = 0; at < part.count; at++) {
      drop_line(part.bands[at].line);
    }
  }
  free(part.bands);
  return good;
}

bool workbook_change_looks(Workbook *book, Looks **looks, const WorkbookArea *area,
                           LookChange change, const void *state) {
  static const Band plain = {WORKBOOK_ROWS - 1, NULL};
  const Looks *old = *looks;
  Changes changes;
  memset(&changes, 0, sizeof changes);
  changes.change = change;
  changes.state = state;
  if (old && old->count && old->references == 1) {
    return change_bands(book, *looks, area, &changes);
  }
  Looks *next = workbook_obtain(book, sizeof *next);
  if (!next) {
    return false;
  }
  next->references = 1;
  const Band *bands = old && old->count ? old->bands : &plain;
  int32_t count = old && old->count ? old->count : 1;
  int32_t from = 0;
  bool good = true;
  for (int32_t at = 0; at < count && good; at++) {
    int32_t last = bands[at].last;
    Line *line = bands[at].line;
    if (from < area->top) {
      good = add_band(book, next, last < area->top - 1 ? last : area->top - 1,
                      hold_line(line));
    }
    if (good && last >= area->top && from <= area->bottom) {
      Line *changed = NULL;
      good = change_line(book, line, area->left, area->right, &changes, &changed) &&
             add_band(book, next, last < area->bottom ? last : area->bottom, changed);
    }
    if (good && last > area->bottom) {
      good = add_band(book, next, last, hold_line(line));
    }
    from = last + 1;
  }
  if (!good) {
    workbook_drop_looks(next);
    return false;
  }
  workbook_drop_looks(*looks);
  *looks = next;
  return true;
}

/* ---------------------------------------------------------------- painting at once */

static int by_top(const void *left, const void *right) {
  const Paint *a = *(const Paint *const *)left, *b = *(const Paint *const *)right;
  return a->area.top != b->area.top ? (a->area.top < b->area.top ? -1 : 1)
                                    : (a > b) - (a < b);
}

static int by_left(const void *left, const void *right) {
  const Paint *a = *(const Paint *const *)left, *b = *(const Paint *const *)right;
  return a->area.left != b->area.left ? (a->area.left < b->area.left ? -1 : 1)
                                      : (a > b) - (a < b);
}

/* The line under paints that are sorted by column. */
static Line *paint_line(Workbook *book, const Paint *const *active, int32_t count) {
  bool apart = true;
  for (int32_t at = 1; at < count && apart; at++) {
    apart = active[at]->area.left > active[at - 1]->area.right;
  }
  Line *line = new_line(book, 2 * count + 2);
  int32_t next = 0;
  for (int32_t at = 0; at < count && line && apart; at++) {
    if (active[at]->area.left > next) {
      add_run(line, active[at]->area.left - 1, NULL);
    }
    next = active[at]->area.right + 1;
    add_run(line, next - 1, active[at]->look == &book->plain ? NULL : active[at]->look);
  }
  while (line && !apart && next < WORKBOOK_COLUMNS) {
    /* The last paint over a column wins until another one starts or it ends. */
    const Paint *top = NULL;
    int32_t end = WORKBOOK_COLUMNS - 1;
    for (int32_t at = 0; at < count; at++) {
      const WorkbookArea *area = &active[at]->area;
      if (area->left > next) {
        end = area->left - 1 < end ? area->left - 1 : end;
        break;
      }
      if (area->right >= next) {
        end = area->right < end ? area->right : end;
        top = !top || active[at] > top ? active[at] : top;
      }
    }
    add_run(line, end, !top || top->look == &book->plain ? NULL : top->look);
    next = end + 1;
  }
  if (line && next < WORKBOOK_COLUMNS) {
    add_run(line, WORKBOOK_COLUMNS - 1, NULL);
  }
  return line ? finish_line(line) : NULL;
}

bool workbook_paint(Workbook *book, Looks **looks, Paint *paints, int32_t count) {
  Looks *next = workbook_obtain(book, sizeof *next);
  size_t size = ((size_t)count + 1) * sizeof(Paint *);
  const Paint **sorted = workbook_obtain(book, size);
  const Paint **active = workbook_obtain(book, size);
  int32_t used = 0, at = 0, active_count = 0, row = 0;
  if (next) {
    next->references = 1;
  }
  for (int32_t i = 0; sorted && i < count; i++) {
    if (workbook_area_valid(&paints[i].area)) {
      sorted[used++] = &paints[i];
    }
  }
  if (sorted) {
    qsort(sorted, (size_t)used, sizeof *sorted, by_top);
  }
  while (next && sorted && active && !book->failed && row < WORKBOOK_ROWS) {
    int32_t kept = 0, end = WORKBOOK_ROWS - 1;
    for (int32_t i = 0; i < active_count; i++) {
      if (active[i]->area.bottom >= row) {
        active[kept++] = active[i];
      }
    }
    int32_t before = kept;
    while (at < used && sorted[at]->area.top == row) {
      active[kept++] = sorted[at++];
    }
    active_count = kept;
    if (kept > before) {
      qsort(active, (size_t)kept, sizeof *active, by_left);
    }
    for (int32_t i = 0; i < kept; i++) {
      end = active[i]->area.bottom < end ? active[i]->area.bottom : end;
    }
    if (at < used && sorted[at]->area.top - 1 < end) {
      end = sorted[at]->area.top - 1;
    }
    Line *line = kept ? paint_line(book, active, kept) : NULL;
    if (!book->failed) {
      add_band(book, next, end, line);
    }
    row = end + 1;
  }
  bool good = next && sorted && active && !book->failed;
  free(sorted);
  free(active);
  if (good) {
    workbook_drop_looks(*looks);
    *looks = next;
  } else {
    workbook_drop_looks(next);
  }
  return good;
}

/* ----------------------------------------------------------------- moving and copying
 */

static Line *shift_line(Workbook *book, Line *old, int32_t start, int32_t count) {
  if (!old) {
    return NULL;
  }
  Line *line = new_line(book, old->count + 3);
  if (!line) {
    return NULL;
  }
  int32_t from = 0;
  const WorkbookLook *before = old->runs[0].look;
  for (int32_t at = 0; at < old->count; at++) {
    int32_t last = old->runs[at].last;
    const WorkbookLook *look = old->runs[at].look;
    if (from < start) {
      add_run(line, last < start - 1 ? last : start - 1, look);
      before = last >= start - 1 ? look : before;
    }
    if (last >= start) {
      if (count > 0 && from <= start) {
        /* New columns look like the one before them, or the old first one. */
        int32_t end = start + count - 1;
        add_run(line, end < WORKBOOK_COLUMNS ? end : WORKBOOK_COLUMNS - 1, before);
      }
      int32_t end = last + count;
      if (last == WORKBOOK_COLUMNS - 1 || end >= WORKBOOK_COLUMNS) {
        end = WORKBOOK_COLUMNS - 1;
      }
      if (end >= start && (count > 0 ? from + count < WORKBOOK_COLUMNS || from <= start
                                     : last >= start - count)) {
        add_run(line, end, look);
      }
    }
    from = last + 1;
  }
  return finish_line(line);
}

static bool shift_columns(Workbook *book, const Looks *old, Looks *next, int32_t start,
                          int32_t count) {
  for (int32_t at = 0; at < old->count; at++) {
    Line *line = shift_line(book, old->bands[at].line, start, count);
    if (book->failed || !add_band(book, next, old->bands[at].last, line)) {
      return false;
    }
  }
  return true;
}

static bool shift_rows(Workbook *book, const Looks *old, Looks *next, int32_t start,
                       int32_t count) {
  int32_t limit = WORKBOOK_ROWS - 1;
  if (count > 0) {
    int32_t cut = band_at(old, start);
    /* New rows look like the one before them, or the old first one. */
    int32_t model = band_at(old, start ? start - 1 : 0);
    for (int32_t at = 0; at < cut; at++) {
      if (!add_band(book, next, old->bands[at].last, hold_line(old->bands[at].line))) {
        return false;
      }
    }
    int32_t first = cut ? old->bands[cut - 1].last + 1 : 0;
    if (first < start &&
        !add_band(book, next, start - 1, hold_line(old->bands[cut].line))) {
      return false;
    }
    int32_t end = start > limit - count ? limit : start + count - 1;
    if (!add_band(book, next, end, hold_line(old->bands[model].line))) {
      return false;
    }
    for (int32_t at = cut; at < old->count && end < limit; at++) {
      int32_t last = old->bands[at].last;
      end = last > limit - count ? limit : last + count;
      if (!add_band(book, next, end, hold_line(old->bands[at].line))) {
        return false;
      }
    }
    return true;
  }
  int32_t gone = start - count - 1;
  int32_t from = 0;
  for (int32_t at = 0; at < old->count; at++) {
    int32_t last = old->bands[at].last;
    int32_t end = -1;
    if (last < start) {
      end = last;
    } else if (last > gone) {
      end = last == limit ? limit : last + count;
    } else if (from < start) {
      end = start - 1;
    }
    if (end >= 0 && !add_band(book, next, end, hold_line(old->bands[at].line))) {
      return false;
    }
    from = last + 1;
  }
  return true;
}

bool workbook_shift_looks(Workbook *book, Looks **looks, bool rows, int32_t start,
                          int32_t count) {
  const Looks *old = *looks;
  if (!old || !old->count) {
    return true;
  }
  Looks *next = workbook_obtain(book, sizeof *next);
  if (!next) {
    return false;
  }
  next->references = 1;
  if (!(rows ? shift_rows : shift_columns)(book, old, next, start, count)) {
    workbook_drop_looks(next);
    return false;
  }
  workbook_drop_looks(*looks);
  *looks = next;
  return true;
}

static const WorkbookLook *replace_look(Workbook *book, const void *state,
                                        const WorkbookLook *look) {
  (void)book;
  (void)look;
  return state;
}

bool workbook_copy_looks(Workbook *book, Looks **looks, int32_t row, int32_t column,
                         const Looks *source, const WorkbookArea *area) {
  /* A plain paste into a plain sheet must not create a style table. */
  if (!source && !*looks) {
    return true;
  }
  int32_t from = area->top;
  while (from <= area->bottom) {
    const Line *line = NULL;
    int32_t last = area->bottom;
    if (source && source->count) {
      const Band *band = &source->bands[band_at(source, from)];
      line = band->line;
      last = band->last < last ? band->last : last;
    }
    int32_t left = area->left;
    while (left <= area->right) {
      const WorkbookLook *look = line_look(line, left);
      int32_t right = left;
      while (right < area->right && line && line_look(line, right + 1) == look) {
        right++;
      }
      right = line ? right : area->right;
      WorkbookArea place = {row + from - area->top, column + left - area->left,
                            row + last - area->top, column + right - area->left};
      if (!workbook_change_looks(book, looks, &place, replace_look,
                                 look ? look : &book->plain)) {
        return false;
      }
      left = right + 1;
    }
    from = last + 1;
  }
  return true;
}

/* --------------------------------------------------------------------------- sizes */

Sizes *workbook_hold_sizes(Sizes *sizes) {
  if (sizes) {
    sizes->references++;
  }
  return sizes;
}

void workbook_drop_sizes(Sizes *sizes) {
  if (sizes && --sizes->references == 0) {
    free(sizes->items);
    free(sizes);
  }
}

const Size *workbook_size_at(const Sizes *sizes, int32_t at) {
  int32_t low = 0, high = sizes ? sizes->count : 0;
  while (low < high) {
    int32_t middle = low + (high - low) / 2;
    const Size *size = &sizes->items[middle];
    if (at < size->first) {
      high = middle;
    } else if (at > size->last) {
      low = middle + 1;
    } else {
      return size;
    }
  }
  return NULL;
}

static bool same_size(const Size *left, const Size *right) {
  return left->points == right->points && left->hidden == right->hidden &&
         left->fixed == right->fixed && left->collapsed == right->collapsed &&
         left->level == right->level;
}

/* Adds what MODEL says for FIRST to LAST. */
static bool add_size(Workbook *book, Sizes *sizes, int32_t first, int32_t last,
                     const Size *model) {
  static const Size plain;
  Size *before = sizes->count ? &sizes->items[sizes->count - 1] : NULL;
  if (first > last || same_size(model, &plain)) {
    return true;
  }
  if (before && before->last == first - 1 && same_size(before, model)) {
    before->last = last;
    return true;
  }
  void *items = sizes->items;
  bool room = workbook_grow(book, &items, &sizes->room, sizes->count, sizeof(Size));
  sizes->items = items;
  if (room) {
    Size size = *model;
    size.first = first;
    size.last = last;
    sizes->items[sizes->count++] = size;
  }
  return room;
}

static Sizes *new_sizes(Workbook *book) {
  Sizes *sizes = workbook_obtain(book, sizeof *sizes);
  if (sizes) {
    sizes->references = 1;
  }
  return sizes;
}

static bool replace_sizes(Sizes **sizes, Sizes *next, bool good) {
  if (good) {
    workbook_drop_sizes(*sizes);
    *sizes = next;
  } else {
    workbook_drop_sizes(next);
  }
  return good;
}

bool workbook_add_size(Workbook *book, Sizes **sizes, const Size *size) {
  if (!*sizes) {
    *sizes = new_sizes(book);
  }
  return *sizes && add_size(book, *sizes, size->first, size->last, size);
}

static Size changed_size(const Size *old, double points, int hidden) {
  Size size;
  memset(&size, 0, sizeof size);
  if (old) {
    size = *old;
  }
  if (points >= 0) {
    size.points = points;
    size.fixed = points > 0;
  }
  if (hidden >= 0) {
    size.hidden = hidden > 0;
  }
  return size;
}

bool workbook_change_sizes(Workbook *book, Sizes **sizes, int32_t first, int32_t last,
                           double points, int hidden) {
  const Sizes *old = *sizes;
  Sizes *next = new_sizes(book);
  bool good = next != NULL;
  int32_t at = first;
  int32_t count = old ? old->count : 0;
  const Size fresh = changed_size(NULL, points, hidden);
  for (int32_t i = 0; i < count && good; i++) {
    const Size *size = &old->items[i];
    if (size->last < first || size->first > last) {
      /* The rest of the changed part comes before what follows it. */
      if (size->first > last && at <= last) {
        good = add_size(book, next, at, last, &fresh);
        at = last + 1;
      }
      good = good && add_size(book, next, size->first, size->last, size);
      continue;
    }
    good = add_size(book, next, size->first, first - 1, size);
    if (size->first > at) {
      good = good && add_size(book, next, at, size->first - 1, &fresh);
      at = size->first;
    }
    int32_t end = size->last < last ? size->last : last;
    const Size changed = changed_size(size, points, hidden);
    good = good && add_size(book, next, at, end, &changed);
    at = end + 1;
    good = good && add_size(book, next, last + 1, size->last, size);
  }
  if (good && at <= last) {
    good = add_size(book, next, at, last, &fresh);
  }
  return next && replace_sizes(sizes, next, good);
}

bool workbook_shift_sizes(Workbook *book, Sizes **sizes, int32_t start, int32_t count,
                          int32_t limit) {
  const Sizes *old = *sizes;
  if (!old) {
    return true;
  }
  Sizes *next = new_sizes(book);
  bool good = next != NULL;
  for (int32_t i = 0; i < old->count && good; i++) {
    const Size *size = &old->items[i];
    int32_t end = size->last < start ? size->last : start - 1;
    good = add_size(book, next, size->first, end, size);
    int32_t first = size->first > start ? size->first : start;
    if (count < 0 && first < start - count) {
      first = start - count;
    }
    if (first <= size->last && first < limit - (count > 0 ? count : 0)) {
      int32_t last = size->last >= limit - count ? limit - 1 : size->last + count;
      good = good && add_size(book, next, first + count, last, size);
    }
  }
  return next && replace_sizes(sizes, next, good);
}
