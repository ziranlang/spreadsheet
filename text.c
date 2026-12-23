#include "files.h"

#include <stdlib.h>
#include <string.h>

/* Texts with a table, such as .csv files, whose encoding and separator no file names.
 */

/* 0x80 to 0x9f in Windows-1252, as the Encoding Standard of the WHATWG has them. */
static const uint16_t windows[32] = {
    0x20ac, 0x81,   0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d,   0x017d, 0x8f,
    0x90,   0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d,   0x017e, 0x0178};

static char *put_character(char *at, uint32_t code) {
  if (code < 0x80) {
    *at++ = (char)code;
    return at;
  }
  if (code < 0x800) {
    *at++ = (char)(0xc0 | code >> 6);
  } else {
    if (code < 0x10000) {
      *at++ = (char)(0xe0 | code >> 12);
    } else {
      *at++ = (char)(0xf0 | code >> 18);
      *at++ = (char)(0x80 | (code >> 12 & 63));
    }
    *at++ = (char)(0x80 | (code >> 6 & 63));
  }
  *at++ = (char)(0x80 | (code & 63));
  return at;
}

/* RFC 3629, table 3-7 of the Unicode Standard. */
static bool is_utf8(const unsigned char *text, size_t length) {
  for (size_t at = 0; at < length;) {
    unsigned char first = text[at];
    size_t more = first < 0x80                    ? 0
                  : first >= 0xc2 && first < 0xe0 ? 1
                  : first >= 0xe0 && first < 0xf0 ? 2
                  : first >= 0xf0 && first < 0xf5 ? 3
                                                  : 4;
    if (more == 4 || more >= length - at) {
      return false;
    }
    if (more) {
      unsigned char second = text[at + 1];
      unsigned char low = first == 0xe0 ? 0xa0 : first == 0xf0 ? 0x90 : 0x80;
      unsigned char high = first == 0xed ? 0x9f : first == 0xf4 ? 0x8f : 0xbf;
      if (second < low || second > high) {
        return false;
      }
    }
    for (size_t i = 2; i <= more; i++) {
      if ((text[at + i] & 0xc0) != 0x80) {
        return false;
      }
    }
    at += more + 1;
  }
  return true;
}

char *workbook_decode_text(const unsigned char *bytes, size_t length, size_t *size) {
  bool little = length > 1 && bytes[0] == 0xff && bytes[1] == 0xfe;
  bool big = length > 1 && bytes[0] == 0xfe && bytes[1] == 0xff;
  if (length > SIZE_MAX / 3 - 1) {
    return NULL;
  }
  /* Three bytes hold every unit of 16 bits and every byte of Windows-1252. */
  char *text = malloc(length * 3 + 1), *at = text;
  if (!text) {
    return NULL;
  }
  if (little || big) {
    for (size_t i = 2; i + 1 < length; i += 2) {
      uint32_t code = (uint32_t)bytes[i + big] | (uint32_t)bytes[i + little] << 8;
      if (code >= 0xd800 && code < 0xdc00 && i + 3 < length) {
        uint32_t low = (uint32_t)bytes[i + 2 + big] | (uint32_t)bytes[i + 2 + little]
                                                          << 8;
        if (low >= 0xdc00 && low < 0xe000) {
          code = 0x10000 + ((code - 0xd800) << 10 | (low - 0xdc00));
          i += 2;
        }
      }
      at = put_character(at, code >= 0xd800 && code < 0xe000 ? 0xfffd : code);
    }
  } else if (is_utf8(bytes, length)) {
    size_t mark = length > 2 && !memcmp(bytes, "\xef\xbb\xbf", 3) ? 3 : 0;
    memcpy(text, bytes + mark, length - mark);
    at += length - mark;
  } else {
    for (size_t i = 0; i < length; i++) {
      bool own = bytes[i] >= 0x80 && bytes[i] < 0xa0;
      at = put_character(at, own ? windows[bytes[i] - 0x80] : bytes[i]);
    }
  }
  *at = 0;
  *size = (size_t)(at - text);
  return text;
}

char workbook_find_separator(const char *text, size_t length) {
  size_t commas = 0, semicolons = 0, tabs = 0;
  bool quoted = false;
  /* The first line that has one of them. */
  for (size_t at = 0; at < length; at++) {
    if (text[at] == '"') {
      quoted = !quoted;
    } else if (!quoted) {
      commas += text[at] == ',';
      semicolons += text[at] == ';';
      tabs += text[at] == '\t';
      if ((text[at] == '\n' || text[at] == '\r') && commas + semicolons + tabs) {
        break;
      }
    }
  }
  return tabs ? '\t' : semicolons > commas ? ';' : ',';
}
