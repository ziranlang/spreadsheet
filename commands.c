#include "store.h"

/* The formatting commands of an editor's toolbar:
 *
 *   500 bold, 501 italic, 502 underline, 503 larger, 504 smaller
 *   510 left, 511 center, 512 right, 513 merge, 514 unmerge
 *   515 less indent, 516 more indent, 517 wrap, 518 center across the selection
 *   520 to 526 number formats, 527 more decimals, 528 fewer decimals
 *   530 to 535 text colors, 540 to 545 fill colors
 *   550 to 552 fonts, 560 to 564 sizes
 *   570 no borders, 571 all, 572 top, 573 bottom, 574 left, 575 right
 *   580 top, 581 middle, 582 bottom, 583 above the line, 584 below the line */

static const char *const formats[] = {
    "General",    "0.00",     "$#,##0.00",          "0.00%",
    "yyyy-mm-dd", "#,##0.00", "yyyy-mm-dd hh:mm:ss"};
static const char *const fonts[] = {"Noto Sans", "Noto Serif", "DejaVu Sans Mono"};
static const uint32_t inks[] = {0x000000ff, 0xc62828ff, 0x168a42ff,
                                0x2457d6ff, 0xffffffff, 0x843bb5ff};
static const uint32_t fills[] = {0xffffffff, 0xffec99ff, 0xb8e8c4ff,
                                 0xb9d8ffff, 0xdac5f4ff, 0xf7c8c8ff};
static const double sizes[] = {10, 12, 14, 18, 24};

/* A toggle gives the whole area the state opposite to its first cell. */
typedef struct {
  int command;
  WorkbookLook first;
  char format[256];
} Command;

static void change_borders(WorkbookLook *look, int command) {
  static const uint8_t sides[] = {WORKBOOK_TOP, WORKBOOK_BOTTOM, WORKBOOK_LEFT,
                                  WORKBOOK_RIGHT};
  for (int at = 0; at < 4; at++) {
    if (command <= 571 || command == 572 + at) {
      WorkbookBorder *border = &look->borders[sides[at]];
      border->style = command == 570 ? 0 : 1;
      border->color = command == 570 ? 0x000000ff : 0x243449ff;
    }
  }
}

static bool apply(const Command *state, WorkbookLook *look) {
  const WorkbookLook *first = &state->first;
  int command = state->command;
  if (command >= 520 && command <= 526) {
    look->format = formats[command - 520];
  } else if (command >= 530 && command <= 535) {
    look->has_ink = true;
    look->ink = inks[command - 530];
  } else if (command >= 540 && command <= 545) {
    look->has_fill = command != 540;
    look->fill = fills[command - 540];
    look->pattern = command != 540;
  } else if (command >= 550 && command <= 552) {
    look->font = fonts[command - 550];
  } else if (command >= 560 && command <= 564) {
    look->size = sizes[command - 560];
  } else if (command >= 570 && command <= 575) {
    change_borders(look, command);
  } else {
    double size = (first->size < 6 ? 10 : first->size) + (command == 503 ? 2 : -2);
    int indent = first->indent + (command == 515 ? -1 : 1);
    switch (command) {
    case 500:
      look->bold = !first->bold;
      break;
    case 501:
      look->italic = !first->italic;
      break;
    case 502:
      look->underline = !first->underline;
      break;
    case 503:
    case 504:
      look->size = size < 6 ? 6 : size > 72 ? 72 : size;
      break;
    case 510:
      look->align = WORKBOOK_ALIGN_LEFT;
      break;
    case 511:
      look->align = WORKBOOK_ALIGN_CENTER;
      break;
    case 512:
      look->align = WORKBOOK_ALIGN_RIGHT;
      break;
    case 515:
    case 516:
      look->indent = (int16_t)(indent < 0 ? 0 : indent > 15 ? 15 : indent);
      look->align = WORKBOOK_ALIGN_LEFT;
      break;
    case 517:
      look->wrap = !first->wrap;
      break;
    case 518:
      look->align = first->align == WORKBOOK_ALIGN_ACROSS ? WORKBOOK_ALIGN_GENERAL
                                                          : WORKBOOK_ALIGN_ACROSS;
      break;
    case 527:
    case 528:
      look->format = state->format;
      break;
    case 580:
      look->vertical = WORKBOOK_VERTICAL_TOP;
      break;
    case 581:
      look->vertical = WORKBOOK_VERTICAL_MIDDLE;
      break;
    case 582:
      look->vertical = WORKBOOK_VERTICAL_BOTTOM;
      break;
    case 583:
      look->script = first->script == 1 ? 0 : 1;
      break;
    case 584:
      look->script = first->script == -1 ? 0 : -1;
      break;
    default:
      return false;
    }
  }
  return true;
}

static const WorkbookLook *commanded(Workbook *book, const void *state,
                                     const WorkbookLook *look) {
  WorkbookLook next = *look;
  return apply(state, &next) ? workbook_keep_look(book, &next) : look;
}

bool workbook_format(Workbook *book, int32_t at, const WorkbookArea *area,
                     int command) {
  if (!workbook_area_valid(area)) {
    return false;
  }
  if (command == 513) {
    return workbook_merge(book, at, area);
  }
  if (command == 514) {
    return workbook_unmerge(book, at, area);
  }
  Command state;
  memset(&state, 0, sizeof state);
  state.command = command;
  state.first = *workbook_look(book, at, area->top, area->left);
  if (command == 527 || command == 528) {
    const char *format = state.first.format;
    if (!strcmp(format, "General")) {
      strcpy(state.format, command == 527 ? "0.0" : "0");
    } else if (!formula_format_decimals(format, strlen(format), command == 527,
                                        state.format, sizeof state.format)) {
      return false;
    }
  }
  WorkbookLook probe = state.first;
  Sheet *sheet = apply(&state, &probe) ? workbook_edit(book, at) : NULL;
  return sheet && workbook_change_looks(book, &sheet->looks, area, commanded, &state) &&
         workbook_changed(book);
}
