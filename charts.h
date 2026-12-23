#ifndef ZIRAN_SPREADSHEET_CHARTS_H
#define ZIRAN_SPREADSHEET_CHARTS_H

/* Charts for the readers and writers of file formats. */

#include "files.h"

WorkbookChart *chart_new(Workbook *book);
WorkbookPlot *chart_add_plot(WorkbookChart *chart, WorkbookChartKind kind);
WorkbookSeries *chart_add_series(Workbook *book, WorkbookPlot *plot);
void chart_add_point(Workbook *book, WorkbookSeries *series, int32_t index,
                     uint32_t color);

/* Writes a chart as an object of a .gnumeric file. PLACE has the attributes that say
 * where it stands. */
void gnumeric_put_chart(XmlText *out, const WorkbookChart *chart, const char *place);

void gnumeric_read_drawn(XmlReader *xml, Shape *shape);

/* The attributes ObjectOffset, Direction and Print for a place between two cells.
 * PARTS are what the object leaves free of the first cell and takes of the last one. */
void gnumeric_put_place(XmlText *out, const char *name, const double parts[4]);

#endif
