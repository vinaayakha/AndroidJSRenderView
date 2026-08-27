#include "style/color.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Named colours (CSS Color Level 4 keyword list)                      */
/* ------------------------------------------------------------------ */

typedef struct { const char* name; uint32_t argb; } named_color;

static const named_color kNamed[] = {
    {"aliceblue",0xFFF0F8FF},{"antiquewhite",0xFFFAEBD7},{"aqua",0xFF00FFFF},
    {"aquamarine",0xFF7FFFD4},{"azure",0xFFF0FFFF},{"beige",0xFFF5F5DC},
    {"bisque",0xFFFFE4C4},{"black",0xFF000000},{"blanchedalmond",0xFFFFEBCD},
    {"blue",0xFF0000FF},{"blueviolet",0xFF8A2BE2},{"brown",0xFFA52A2A},
    {"burlywood",0xFFDEB887},{"cadetblue",0xFF5F9EA0},{"chartreuse",0xFF7FFF00},
    {"chocolate",0xFFD2691E},{"coral",0xFFFF7F50},{"cornflowerblue",0xFF6495ED},
    {"cornsilk",0xFFFFF8DC},{"crimson",0xFFDC143C},{"cyan",0xFF00FFFF},
    {"darkblue",0xFF00008B},{"darkcyan",0xFF008B8B},{"darkgoldenrod",0xFFB8860B},
    {"darkgray",0xFFA9A9A9},{"darkgreen",0xFF006400},{"darkgrey",0xFFA9A9A9},
    {"darkkhaki",0xFFBDB76B},{"darkmagenta",0xFF8B008B},{"darkolivegreen",0xFF556B2F},
    {"darkorange",0xFFFF8C00},{"darkorchid",0xFF9932CC},{"darkred",0xFF8B0000},
    {"darksalmon",0xFFE9967A},{"darkseagreen",0xFF8FBC8F},{"darkslateblue",0xFF483D8B},
    {"darkslategray",0xFF2F4F4F},{"darkslategrey",0xFF2F4F4F},{"darkturquoise",0xFF00CED1},
    {"darkviolet",0xFF9400D3},{"deeppink",0xFFFF1493},{"deepskyblue",0xFF00BFFF},
    {"dimgray",0xFF696969},{"dimgrey",0xFF696969},{"dodgerblue",0xFF1E90FF},
    {"firebrick",0xFFB22222},{"floralwhite",0xFFFFFAF0},{"forestgreen",0xFF228B22},
    {"fuchsia",0xFFFF00FF},{"gainsboro",0xFFDCDCDC},{"ghostwhite",0xFFF8F8FF},
    {"gold",0xFFFFD700},{"goldenrod",0xFFDAA520},{"gray",0xFF808080},
    {"green",0xFF008000},{"greenyellow",0xFFADFF2F},{"grey",0xFF808080},
    {"honeydew",0xFFF0FFF0},{"hotpink",0xFFFF69B4},{"indianred",0xFFCD5C5C},
    {"indigo",0xFF4B0082},{"ivory",0xFFFFFFF0},{"khaki",0xFFF0E68C},
    {"lavender",0xFFE6E6FA},{"lavenderblush",0xFFFFF0F5},{"lawngreen",0xFF7CFC00},
    {"lemonchiffon",0xFFFFFACD},{"lightblue",0xFFADD8E6},{"lightcoral",0xFFF08080},
    {"lightcyan",0xFFE0FFFF},{"lightgoldenrodyellow",0xFFFAFAD2},{"lightgray",0xFFD3D3D3},
    {"lightgreen",0xFF90EE90},{"lightgrey",0xFFD3D3D3},{"lightpink",0xFFFFB6C1},
    {"lightsalmon",0xFFFFA07A},{"lightseagreen",0xFF20B2AA},{"lightskyblue",0xFF87CEFA},
    {"lightslategray",0xFF778899},{"lightslategrey",0xFF778899},{"lightsteelblue",0xFFB0C4DE},
    {"lightyellow",0xFFFFFFE0},{"lime",0xFF00FF00},{"limegreen",0xFF32CD32},
    {"linen",0xFFFAF0E6},{"magenta",0xFFFF00FF},{"maroon",0xFF800000},
    {"mediumaquamarine",0xFF66CDAA},{"mediumblue",0xFF0000CD},{"mediumorchid",0xFFBA55D3},
    {"mediumpurple",0xFF9370DB},{"mediumseagreen",0xFF3CB371},{"mediumslateblue",0xFF7B68EE},
    {"mediumspringgreen",0xFF00FA9A},{"mediumturquoise",0xFF48D1CC},
    {"mediumvioletred",0xFFC71585},{"midnightblue",0xFF191970},{"mintcream",0xFFF5FFFA},
    {"mistyrose",0xFFFFE4E1},{"moccasin",0xFFFFE4B5},{"navajowhite",0xFFFFDEAD},
    {"navy",0xFF000080},{"oldlace",0xFFFDF5E6},{"olive",0xFF808000},
    {"olivedrab",0xFF6B8E23},{"orange",0xFFFFA500},{"orangered",0xFFFF4500},
    {"orchid",0xFFDA70D6},{"palegoldenrod",0xFFEEE8AA},{"palegreen",0xFF98FB98},
    {"paleturquoise",0xFFAFEEEE},{"palevioletred",0xFFDB7093},{"papayawhip",0xFFFFEFD5},
    {"peachpuff",0xFFFFDAB9},{"peru",0xFFCD853F},{"pink",0xFFFFC0CB},
    {"plum",0xFFDDA0DD},{"powderblue",0xFFB0E0E6},{"purple",0xFF800080},
    {"rebeccapurple",0xFF663399},{"red",0xFFFF0000},{"rosybrown",0xFFBC8F8F},
    {"royalblue",0xFF4169E1},{"saddlebrown",0xFF8B4513},{"salmon",0xFFFA8072},
    {"sandybrown",0xFFF4A460},{"seagreen",0xFF2E8B57},{"seashell",0xFFFFF5EE},
    {"sienna",0xFFA0522D},{"silver",0xFFC0C0C0},{"skyblue",0xFF87CEEB},
    {"slateblue",0xFF6A5ACD},{"slategray",0xFF708090},{"slategrey",0xFF708090},
    {"snow",0xFFFFFAFA},{"springgreen",0xFF00FF7F},{"steelblue",0xFF4682B4},
    {"tan",0xFFD2B48C},{"teal",0xFF008080},{"thistle",0xFFD8BFD8},
    {"tomato",0xFFFF6347},{"turquoise",0xFF40E0D0},{"violet",0xFFEE82EE},
    {"wheat",0xFFF5DEB3},{"white",0xFFFFFFFF},{"whitesmoke",0xFFF5F5F5},
    {"yellow",0xFFFFFF00},{"yellowgreen",0xFF9ACD32},
};

/* ------------------------------------------------------------------ */

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void skip_ws(const char** p, const char* end) {
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\n' ||
                        **p == '\r' || **p == '\f' || **p == ',')) (*p)++;
}

/* Parses a number, then tells the caller whether a '%' followed. */
static int parse_num(const char** p, const char* end, float* out, int* was_pct) {
    skip_ws(p, end);
    const char* start = *p;
    if (*p < end && (**p == '+' || **p == '-')) (*p)++;
    int digits = 0;
    while (*p < end && **p >= '0' && **p <= '9') { (*p)++; digits++; }
    if (*p < end && **p == '.') {
        (*p)++;
        while (*p < end && **p >= '0' && **p <= '9') { (*p)++; digits++; }
    }
    if (!digits) return 0;

    char buf[32];
    size_t n = (size_t)(*p - start);
    if (n >= sizeof(buf)) return 0;
    memcpy(buf, start, n);
    buf[n] = '\0';
    *out = strtof(buf, NULL);

    *was_pct = 0;
    if (*p < end && **p == '%') { (*p)++; *was_pct = 1; }
    return 1;
}

static uint32_t clamp255(float v) {
    if (v <= 0.f) return 0;
    if (v >= 255.f) return 255;
    return (uint32_t)(v + 0.5f);
}

static float hue_to_rgb(float p, float q, float t) {
    if (t < 0.f) t += 1.f;
    if (t > 1.f) t -= 1.f;
    if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
    if (t < 1.f / 2.f) return q;
    if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
    return p;
}

uint32_t css_parse_color(const char* s, size_t len) {
    /* trim */
    while (len && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) { s++; len--; }
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                   s[len - 1] == '\n' || s[len - 1] == '\r')) len--;
    if (!len) return JSRV_COLOR_INVALID;

    if (*s == '#') {
        const char* h = s + 1;
        size_t n = len - 1;
        int v[8];
        if (n != 3 && n != 4 && n != 6 && n != 8) return JSRV_COLOR_INVALID;
        for (size_t i = 0; i < n; i++) {
            v[i] = hex_val(h[i]);
            if (v[i] < 0) return JSRV_COLOR_INVALID;
        }
        if (n == 3 || n == 4) {
            uint32_t r = (uint32_t)(v[0] * 17), g = (uint32_t)(v[1] * 17),
                     b = (uint32_t)(v[2] * 17);
            uint32_t a = n == 4 ? (uint32_t)(v[3] * 17) : 255u;
            return (a << 24) | (r << 16) | (g << 8) | b;
        }
        uint32_t r = (uint32_t)(v[0] * 16 + v[1]);
        uint32_t g = (uint32_t)(v[2] * 16 + v[3]);
        uint32_t b = (uint32_t)(v[4] * 16 + v[5]);
        uint32_t a = n == 8 ? (uint32_t)(v[6] * 16 + v[7]) : 255u;
        return (a << 24) | (r << 16) | (g << 8) | b;
    }

    const char* end = s + len;

    if (len > 4 && (memcmp(s, "rgb(", 4) == 0 || memcmp(s, "rgba", 4) == 0)) {
        const char* p = s + (s[3] == '(' ? 4 : 5);
        float c[3], a = 1.f;
        int pct;
        for (int i = 0; i < 3; i++) {
            if (!parse_num(&p, end, &c[i], &pct)) return JSRV_COLOR_INVALID;
            if (pct) c[i] = c[i] * 2.55f;
        }
        skip_ws(&p, end);
        if (p < end && *p == '/') { p++; }
        float av;
        if (parse_num(&p, end, &av, &pct)) a = pct ? av * 0.01f : av;
        return (clamp255(a * 255.f) << 24) | (clamp255(c[0]) << 16) |
               (clamp255(c[1]) << 8) | clamp255(c[2]);
    }

    if (len > 4 && (memcmp(s, "hsl(", 4) == 0 || memcmp(s, "hsla", 4) == 0)) {
        const char* p = s + (s[3] == '(' ? 4 : 5);
        float h, sat, light, a = 1.f;
        int pct;
        if (!parse_num(&p, end, &h, &pct))     return JSRV_COLOR_INVALID;
        if (!parse_num(&p, end, &sat, &pct))   return JSRV_COLOR_INVALID;
        if (!parse_num(&p, end, &light, &pct)) return JSRV_COLOR_INVALID;
        skip_ws(&p, end);
        if (p < end && *p == '/') p++;
        float av;
        if (parse_num(&p, end, &av, &pct)) a = pct ? av * 0.01f : av;

        h = fmodf(h, 360.f);
        if (h < 0.f) h += 360.f;
        h /= 360.f;
        sat *= 0.01f;
        light *= 0.01f;
        if (sat < 0.f) sat = 0.f; else if (sat > 1.f) sat = 1.f;
        if (light < 0.f) light = 0.f; else if (light > 1.f) light = 1.f;

        float r, g, b;
        if (sat == 0.f) {
            r = g = b = light;
        } else {
            float q = light < 0.5f ? light * (1.f + sat) : light + sat - light * sat;
            float pp = 2.f * light - q;
            r = hue_to_rgb(pp, q, h + 1.f / 3.f);
            g = hue_to_rgb(pp, q, h);
            b = hue_to_rgb(pp, q, h - 1.f / 3.f);
        }
        return (clamp255(a * 255.f) << 24) | (clamp255(r * 255.f) << 16) |
               (clamp255(g * 255.f) << 8) | clamp255(b * 255.f);
    }

    if (len == 11 && memcmp(s, "transparent", 11) == 0) return 0x00000000u;
    if (len == 12 && (memcmp(s, "currentColor", 12) == 0 ||
                      memcmp(s, "currentcolor", 12) == 0)) return JSRV_CURRENT_COLOR;
    if (len == 4 && memcmp(s, "none", 4) == 0) return 0x00000000u;

    /* Named colours: binary search, table is sorted. */
    size_t lo = 0, hi = sizeof(kNamed) / sizeof(kNamed[0]);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const char* nm = kNamed[mid].name;
        size_t nlen = strlen(nm);
        size_t cmp_len = nlen < len ? nlen : len;
        int c = 0;
        for (size_t i = 0; i < cmp_len; i++) {
            char a = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] + 32) : s[i];
            if (a != nm[i]) { c = (unsigned char)a < (unsigned char)nm[i] ? -1 : 1; break; }
        }
        if (c == 0 && nlen != len) c = len < nlen ? -1 : 1;
        if (c == 0) return kNamed[mid].argb;
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return JSRV_COLOR_INVALID;
}

uint32_t css_color_lerp(uint32_t a, uint32_t b, float t) {
    if (t <= 0.f) return a;
    if (t >= 1.f) return b;
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        float ca = (float)((a >> shift) & 0xFFu);
        float cb = (float)((b >> shift) & 0xFFu);
        out |= clamp255(ca + (cb - ca) * t) << shift;
    }
    return out;
}
