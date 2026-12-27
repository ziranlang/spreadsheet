#ifndef ZIRAN_SPREADSHEET_PIVOTS_H
#define ZIRAN_SPREADSHEET_PIVOTS_H

#include "store.h"

/* ECMA-376 part 1, 18.10. Pivot results are already materialized in the
 * worksheet. Axis entries index pivot items, which in turn index the cache's
 * shared values. Never infer a pivot or an item from cell captions. */
typedef struct {
  void *data;
  int count;
} List;

typedef enum {
  UNGROUPED,
  RANGE,
  SECONDS,
  MINUTES,
  HOURS,
  DAYS,
  MONTHS,
  QUARTERS,
  YEARS,
  DISCRETE
} Grouping;

typedef struct {
  const char *name, *caption;
  List values, items, subtotals;
  bool page, derived, dimension, statistics;
  int base;
  Grouping group;
  List shared, mapping;
  double start, end, interval;
  int selection;
} Field;

typedef enum {
  SUM,
  COUNT,
  COUNT_NUMBERS,
  AVERAGE,
  MINIMUM,
  MAXIMUM,
  PRODUCT,
  STD_DEV,
  STD_DEV_P,
  VARIANCE,
  VARIANCE_P,
  UNKNOWN
} Aggregate;

typedef struct {
  const char *name;
  int field;
  Aggregate subtotal;
} Measure;

typedef struct {
  int index;
  const char *caption;
  bool hidden, added;
} Item;

typedef struct {
  List indices;
  int measure;
  bool grand, subtotal, skip, added;
  Aggregate function;
} Entry;

typedef struct {
  List fields, entries;
  int offset;
  bool measures;
} Axis;

typedef enum {
  EQUAL,
  UNEQUAL,
  LESS,
  LESS_EQUAL,
  GREATER,
  GREATER_EQUAL,
  BETWEEN,
  OUTSIDE,
  BEGINS,
  NOT_BEGINS,
  ENDS,
  NOT_ENDS,
  CONTAINS,
  NOT_CONTAINS
} Comparison;

typedef struct {
  int field, measure;
  Comparison comparison;
  const char *first, *second;
  double low, high;
  bool date, bottom;
  double rank;

  enum { RANK_ITEMS, RANK_PERCENT, RANK_SUM } ranking;

  enum {
    FIXED_DATE,
    REL_DAY,
    REL_WEEK,
    REL_MONTH,
    REL_QUARTER,
    REL_YEAR,
    YEAR_TO_DATE,
    IN_MONTH,
    IN_QUARTER
  } period;

  int offset;
} PivotFilter;

typedef struct Pivot {
  const struct Pivot *next;
  WorkbookArea area, source;
  const char *sheet;
  List fields, measures, filters;
  Axis rows, columns;
  const char *definition, *cache, *records, *records_id;
  const char *name, *cache_path, *records_path;
  int64_t cache_id, record_count;
  bool partial, moved;
} Pivot;

#define AT(list, type, i) (((type *)(list).data)[i])

void *pivot_storage(Workbook *book, size_t bytes);
void *pivot_append(Workbook *book, List *list, size_t size);
bool pivot_date(const char *text, bool from_1904, double *serial);
bool pivot_matches(Workbook *book, const Pivot *p, int at, int source);
void pivot_warning(Workbook *book, Sheet *sheet);

#endif
