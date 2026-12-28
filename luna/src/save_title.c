#include "save_manager.h"

/* The browser font supports Latin text. Fold full-width Latin characters
 * in PS1 headers and PS2 icon.sys titles, leaving the on-card bytes intact.
 * Fall back to the save ID if the title cannot be displayed faithfully. */
static char latinGlyph(unsigned code) {
  if (code >= 0x824f && code <= 0x8258) return '0' + code - 0x824f;
  if (code >= 0x8260 && code <= 0x8279) return 'A' + code - 0x8260;
  if (code >= 0x8281 && code <= 0x829a) return 'a' + code - 0x8281;
  switch (code) {
    case 0x8140: return ' ';
    case 0x8143: return ',';
    case 0x8144: return '.';
    case 0x8146: return ':';
    case 0x8147: return ';';
    case 0x8148: return '?';
    case 0x8149: return '!';
    case 0x815b: case 0x815c: case 0x817c: return '-';
    case 0x815e: return '/';
    case 0x8165: case 0x8166: return '\'';
    case 0x8167: case 0x8168: return '"';
    case 0x8169: return '(';
    case 0x816a: return ')';
    case 0x817b: return '+';
    case 0x8194: return '#';
    case 0x8195: return '&';
    default: return 0;
  }
}

void saveTitle(char out[96], const unsigned char *sjis) {
  unsigned used = 0;
  for (unsigned i = 0; i < 64 && sjis[i]; ++i) {
    unsigned c = sjis[i];
    if (c >= 0x80 && i + 1 < 64) c = latinGlyph((c << 8) | sjis[++i]);
    if (c == '\r' || c == '\n') c = ' ';
    if (c < 32 || c > 126) { used = 0; break; }
    if (c != ' ' || (used && out[used-1] != ' ')) out[used++] = (char)c;
  }
  if (used && out[used-1] == ' ') --used;
  out[used] = 0;
}
