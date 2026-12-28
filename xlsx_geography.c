#include "xlsx.h"
#include "../zip/deflate.h"

#include <math.h>
#include <stdio.h>

/* ChartEx country polygons come from the workbook. Never query a geocoder.
 * Bound both the nested DEFLATE stream and the expanded display geometry. */
enum { GEO_LIMIT = 8 * 1024 * 1024, GEO_POINTS = 200000 };

static int geo_chunk(void *state, const unsigned char *bytes, size_t length) {
  XmlText *out = state;
  if (length > GEO_LIMIT - out->length) return 0;
  xml_put_bytes(out, (const char *)bytes, length);
  return !out->failed;
}

static bool geo_expand(const char *text, size_t length, XmlText *clear) {
  if (!text || length > GEO_LIMIT) return false;
  unsigned char *bytes = malloc(length + 5);
  if (!bytes) return false;
  size_t n = 0;
  unsigned bits = 0, buffer = 0, padding = 0;
  for (size_t i = 0; i < length; i++) {
    const char *alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (strchr(" \t\r\n", text[i])) continue;
    if (text[i] == '=' && padding < 2) { padding++; continue; }
    const char *digit = strchr(alphabet, text[i]);
    if (!digit || padding) goto fail;
    buffer = (buffer << 6) | (unsigned)(digit - alphabet);
    bits += 6;
    if (bits >= 8) bytes[n++] = (unsigned char)(buffer >> (bits -= 8));
  }
  if (!n || bits != padding * 2) goto fail;
  /* Some Excel writers stop at SYNC_FLUSH. End that stream with an empty
   * final stored block, leaving already complete streams unchanged. */
  if (n >= 4 && !memcmp(bytes + n - 4, "\0\0\xff\xff", 4)) {
    memcpy(bytes + n, "\1\0\0\xff\xff", 5);
    n += 5;
  }
  int ok = ziran_zip_inflate(bytes, n, SIZE_MAX, geo_chunk, clear);
  free(bytes);
  return ok == 1;
fail:
  free(bytes);
  return false;
}

typedef struct {
  XmlText rows;
  int west, east, north, south, points, rings;
} MapData;

/* Bing Point Compression pairs signed longitude and latitude deltas in
 * units of 1e-5 degrees. Its last two digits are '_' then '-'. */
static bool geo_rings(MapData *map, const char *rings, const char *name) {
  if (!rings || strncmp(rings, "1,", 2)) return false;
  const char *digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
  const char *p = rings + 2;
  xml_put(&map->rows, "p\t");
  xml_put(&map->rows, name);
  xml_put(&map->rows, "\t");
  do {
    int x = 0, y = 0, count = 0;
    while (*p && *p != ',') {
      uint64_t pair = 0;
      for (int shift = 0;; shift += 5) {
        if (!*p || shift > 55) return false;
        const char *digit = strchr(digits, *p++);
        if (!digit) return false;
        int d = (int)(digit - digits);
        pair |= (uint64_t)(d & 31) << shift;
        if (d < 32) break;
      }
      if (pair > 6000000000000000ULL || ++map->points > GEO_POINTS) return false;
      int64_t sum = (int64_t)((sqrt(8.0 * pair + 1) - 1) / 2);
      int64_t b = (int64_t)pair - sum * (sum + 1) / 2, a = sum - b;
      if (a < 0 || b < 0) return false;
      x += (int)(a % 2 ? -(a + 1) / 2 : a / 2);
      y += (int)(b % 2 ? -(b + 1) / 2 : b / 2);
      if (abs(x) > 18000000 || abs(y) > 9000000) return false;
      if (x < map->west) map->west = x;
      if (x > map->east) map->east = x;
      if (y > map->north) map->north = y;
      if (y < map->south) map->south = y;
      char pt[48];
      snprintf(pt, sizeof pt, "%c%d %d", count++ ? 'L' : 'M', x, -y);
      xml_put(&map->rows, pt);
    }
    if (count < 3 || ++map->rings > 8192) return false;
    xml_put(&map->rows, "Z");
  } while (*p && *p++ == ',');
  xml_put(&map->rows, "\n");
  return !map->rows.failed && map->rows.length <= GEO_LIMIT;
}

static bool geo_name(const char *name) {
  return name && *name && strlen(name) <= 256 && !strpbrk(name, "\t\r\n");
}

/* Compact tab-separated records for the chart descriptor. Keep attribution,
 * country aliases and paths separate from the live category/value ranges. */
static bool geo_read(XmlReader *xml, MapData *map) {
  char country[257] = "", region[257] = "";
  int depth = 0, root = xml->depth;
  size_t start = xml->at;
  for (;;) {
    XmlEvent event = xml_next(xml);
    if (event == XML_FAILED || xml->at - start > GEO_LIMIT) return false;
    /* Inline clear data shares the chart reader. Leave siblings to the caller. */
    if (event == XML_END || (event == XML_CLOSE && xml->depth < root))
      return map->points && map->west < map->east && map->south < map->north;
    if (event == XML_CLOSE && xml->depth < depth) region[0] = 0;
    if (event != XML_OPEN || xml->space != CHART_EX) continue;
    if (xml_is(xml, CHART_EX, "geoLocationQuery")) {
      const char *name = xml_get(xml, XML_NONE, "countryRegion");
      strcpy(country, geo_name(name) ? name : "");
    } else if (xml_is(xml, CHART_EX, "geoLocation") && *country) {
      const char *name = xml_get(xml, XML_NONE, "entityName");
      if (geo_name(name)) {
        xml_put(&map->rows, "a\t");
        xml_put(&map->rows, country);
        xml_put(&map->rows, "\t");
        xml_put(&map->rows, name);
        xml_put(&map->rows, "\n");
      }
      country[0] = 0;
    } else if (xml_is(xml, CHART_EX, "geoData")) {
      const char *name = xml_get(xml, XML_NONE, "entityName");
      if (!geo_name(name)) return false;
      strcpy(region, name);
      depth = xml->depth;
    } else if (xml_is(xml, CHART_EX, "geoPolygon")) {
      if (!*region || !geo_rings(map, xml_get(xml, XML_NONE, "pcaRings"), region)) return false;
    } else if (xml_is(xml, CHART_EX, "copyright")) {
      size_t length;
      const char *credit = xml_content(xml, &length);
      if (!geo_name(credit)) return false;
      xml_put(&map->rows, "c\t");
      xml_put(&map->rows, credit);
      xml_put(&map->rows, "\n");
    }
    if (map->rows.failed || map->rows.length > GEO_LIMIT) return false;
  }
}

const char *xlsx_geography(Workbook *book, XmlReader *source) {
  MapData map = {.west = 18000000, .east = -18000000, .north = -9000000, .south = 9000000};
  const char *credit = xml_get(source, XML_NONE, "attribution");
  if (geo_name(credit)) {
    xml_put(&map.rows, "c\t");
    xml_put(&map.rows, credit);
    xml_put(&map.rows, "\n");
  }
  const char *result = NULL;
  int depth = source->depth;
  while (xml_child(source, depth)) {
    if (!xml_is(source, CHART_EX, "geoCache")) continue;
    if (!xml_child(source, depth + 1)) break;
    bool valid = false;
    if (xml_is(source, CHART_EX, "clear")) {
      valid = geo_read(source, &map);
    } else if (xml_is(source, CHART_EX, "binary")) {
      size_t length = 0;
      const char *data = xml_content(source, &length);
      XmlText clear = {0};
      if (geo_expand(data, length, &clear)) {
        XmlReader *xml = calloc(1, sizeof *xml);
        if (xml) {
          xml_start(xml, clear.text, clear.length, xlsx_spaces);
          valid = geo_read(xml, &map);
          xml_finish(xml);
          free(xml);
        }
      }
      xml_free(&clear);
    }
    if (valid) {
      char bounds[96];
      snprintf(bounds, sizeof bounds, "b\t%d\t%d\t%d\t%d", map.west, -map.north,
               map.east - map.west, map.north - map.south);
      xml_put(&map.rows, bounds);
      if (!map.rows.failed) result = workbook_text(book, map.rows.text, map.rows.length);
    }
    break;
  }
  xml_free(&map.rows);
  return result;
}
