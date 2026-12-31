/* Glyph names and the standard single-byte encodings. */
#include "internal.h"

static const struct { const char *n; uint16_t u; } names[] = {
{"space",0x20},{"exclam",0x21},{"quotedbl",0x22},{"numbersign",0x23},{"dollar",0x24},{"percent",0x25},
{"ampersand",0x26},{"quotesingle",0x27},{"parenleft",0x28},{"parenright",0x29},{"asterisk",0x2a},{"plus",0x2b},
{"comma",0x2c},{"hyphen",0x2d},{"period",0x2e},{"slash",0x2f},{"zero",0x30},{"one",0x31},{"two",0x32},
{"three",0x33},{"four",0x34},{"five",0x35},{"six",0x36},{"seven",0x37},{"eight",0x38},{"nine",0x39},
{"colon",0x3a},{"semicolon",0x3b},{"less",0x3c},{"equal",0x3d},{"greater",0x3e},{"question",0x3f},{"at",0x40},
{"bracketleft",0x5b},{"backslash",0x5c},{"bracketright",0x5d},{"asciicircum",0x5e},{"underscore",0x5f},
{"grave",0x60},{"braceleft",0x7b},{"bar",0x7c},{"braceright",0x7d},{"asciitilde",0x7e},
{"exclamdown",0xa1},{"cent",0xa2},{"sterling",0xa3},{"currency",0xa4},{"yen",0xa5},{"brokenbar",0xa6},
{"section",0xa7},{"dieresis",0xa8},{"copyright",0xa9},{"ordfeminine",0xaa},{"guillemotleft",0xab},
{"logicalnot",0xac},{"registered",0xae},{"macron",0xaf},{"degree",0xb0},{"plusminus",0xb1},{"twosuperior",0xb2},
{"threesuperior",0xb3},{"acute",0xb4},{"mu",0xb5},{"paragraph",0xb6},{"periodcentered",0xb7},{"cedilla",0xb8},
{"onesuperior",0xb9},{"ordmasculine",0xba},{"guillemotright",0xbb},{"onequarter",0xbc},{"onehalf",0xbd},
{"threequarters",0xbe},{"questiondown",0xbf},{"Agrave",0xc0},{"Aacute",0xc1},{"Acircumflex",0xc2},{"Atilde",0xc3},
{"Adieresis",0xc4},{"Aring",0xc5},{"AE",0xc6},{"Ccedilla",0xc7},{"Egrave",0xc8},{"Eacute",0xc9},
{"Ecircumflex",0xca},{"Edieresis",0xcb},{"Igrave",0xcc},{"Iacute",0xcd},{"Icircumflex",0xce},{"Idieresis",0xcf},
{"Eth",0xd0},{"Ntilde",0xd1},{"Ograve",0xd2},{"Oacute",0xd3},{"Ocircumflex",0xd4},{"Otilde",0xd5},
{"Odieresis",0xd6},{"multiply",0xd7},{"Oslash",0xd8},{"Ugrave",0xd9},{"Uacute",0xda},{"Ucircumflex",0xdb},
{"Udieresis",0xdc},{"Yacute",0xdd},{"Thorn",0xde},{"germandbls",0xdf},{"agrave",0xe0},{"aacute",0xe1},
{"acircumflex",0xe2},{"atilde",0xe3},{"adieresis",0xe4},{"aring",0xe5},{"ae",0xe6},{"ccedilla",0xe7},
{"egrave",0xe8},{"eacute",0xe9},{"ecircumflex",0xea},{"edieresis",0xeb},{"igrave",0xec},{"iacute",0xed},
{"icircumflex",0xee},{"idieresis",0xef},{"eth",0xf0},{"ntilde",0xf1},{"ograve",0xf2},{"oacute",0xf3},
{"ocircumflex",0xf4},{"otilde",0xf5},{"odieresis",0xf6},{"divide",0xf7},{"oslash",0xf8},{"ugrave",0xf9},
{"uacute",0xfa},{"ucircumflex",0xfb},{"udieresis",0xfc},{"yacute",0xfd},{"thorn",0xfe},{"ydieresis",0xff},
{"Amacron",0x100},{"amacron",0x101},{"Abreve",0x102},{"abreve",0x103},{"Aogonek",0x104},{"aogonek",0x105},
{"Cacute",0x106},{"cacute",0x107},{"Ccaron",0x10c},{"ccaron",0x10d},{"Dcaron",0x10e},{"dcaron",0x10f},
{"Dcroat",0x110},{"dcroat",0x111},{"Emacron",0x112},{"emacron",0x113},{"Edotaccent",0x116},{"edotaccent",0x117},
{"Eogonek",0x118},{"eogonek",0x119},{"Ecaron",0x11a},{"ecaron",0x11b},{"Gbreve",0x11e},{"gbreve",0x11f},
{"Gcommaaccent",0x122},{"gcommaaccent",0x123},{"Imacron",0x12a},{"imacron",0x12b},{"Iogonek",0x12e},
{"iogonek",0x12f},{"Idotaccent",0x130},{"dotlessi",0x131},{"Kcommaaccent",0x136},{"kcommaaccent",0x137},
{"Lacute",0x139},{"lacute",0x13a},{"Lcommaaccent",0x13b},{"lcommaaccent",0x13c},{"Lcaron",0x13d},{"lcaron",0x13e},
{"Lslash",0x141},{"lslash",0x142},{"Nacute",0x143},{"nacute",0x144},{"Ncommaaccent",0x145},{"ncommaaccent",0x146},
{"Ncaron",0x147},{"ncaron",0x148},{"Omacron",0x14c},{"omacron",0x14d},{"Ohungarumlaut",0x150},
{"ohungarumlaut",0x151},{"OE",0x152},{"oe",0x153},{"Racute",0x154},{"racute",0x155},{"Rcommaaccent",0x156},
{"rcommaaccent",0x157},{"Rcaron",0x158},{"rcaron",0x159},{"Sacute",0x15a},{"sacute",0x15b},{"Scedilla",0x15e},
{"scedilla",0x15f},{"Scaron",0x160},{"scaron",0x161},{"Tcommaaccent",0x162},{"tcommaaccent",0x163},
{"Tcaron",0x164},{"tcaron",0x165},{"Umacron",0x16a},{"umacron",0x16b},{"Uring",0x16e},{"uring",0x16f},
{"Uhungarumlaut",0x170},{"uhungarumlaut",0x171},{"Uogonek",0x172},{"uogonek",0x173},{"Ydieresis",0x178},
{"Zacute",0x179},{"zacute",0x17a},{"Zdotaccent",0x17b},{"zdotaccent",0x17c},{"Zcaron",0x17d},{"zcaron",0x17e},
{"florin",0x192},{"Scommaaccent",0x218},{"scommaaccent",0x219},{"dotlessj",0x237},
{"circumflex",0x2c6},{"caron",0x2c7},{"breve",0x2d8},{"dotaccent",0x2d9},{"ring",0x2da},{"ogonek",0x2db},
{"tilde",0x2dc},{"hungarumlaut",0x2dd},
{"Alpha",0x391},{"Beta",0x392},{"Gamma",0x393},{"Delta",0x394},{"Epsilon",0x395},{"Zeta",0x396},{"Eta",0x397},
{"Theta",0x398},{"Iota",0x399},{"Kappa",0x39a},{"Lambda",0x39b},{"Mu",0x39c},{"Nu",0x39d},{"Xi",0x39e},
{"Omicron",0x39f},{"Pi",0x3a0},{"Rho",0x3a1},{"Sigma",0x3a3},{"Tau",0x3a4},{"Upsilon",0x3a5},{"Phi",0x3a6},
{"Chi",0x3a7},{"Psi",0x3a8},{"Omega",0x3a9},{"alpha",0x3b1},{"beta",0x3b2},{"gamma",0x3b3},{"delta",0x3b4},
{"epsilon",0x3b5},{"zeta",0x3b6},{"eta",0x3b7},{"theta",0x3b8},{"iota",0x3b9},{"kappa",0x3ba},{"lambda",0x3bb},
{"mu",0x3bc},{"nu",0x3bd},{"xi",0x3be},{"omicron",0x3bf},{"pi",0x3c0},{"rho",0x3c1},{"sigma1",0x3c2},
{"sigma",0x3c3},{"tau",0x3c4},{"upsilon",0x3c5},{"phi",0x3c6},{"chi",0x3c7},{"psi",0x3c8},{"omega",0x3c9},
{"theta1",0x3d1},{"Upsilon1",0x3d2},{"phi1",0x3d5},{"omega1",0x3d6},{"epsilon1",0x3f5},
{"endash",0x2013},{"emdash",0x2014},{"quoteleft",0x2018},{"quoteright",0x2019},{"quotesinglbase",0x201a},
{"quotedblleft",0x201c},{"quotedblright",0x201d},{"quotedblbase",0x201e},{"dagger",0x2020},{"daggerdbl",0x2021},
{"bullet",0x2022},{"ellipsis",0x2026},{"perthousand",0x2030},{"minute",0x2032},{"second",0x2033},
{"guilsinglleft",0x2039},{"guilsinglright",0x203a},{"fraction",0x2044},{"Euro",0x20ac},{"Ifraktur",0x2111},
{"weierstrass",0x2118},{"Rfraktur",0x211c},{"trademark",0x2122},{"Omega",0x2126},{"aleph",0x2135},
{"arrowleft",0x2190},{"arrowup",0x2191},{"arrowright",0x2192},{"arrowdown",0x2193},{"arrowboth",0x2194},
{"carriagereturn",0x21b5},{"arrowdblleft",0x21d0},{"arrowdblup",0x21d1},{"arrowdblright",0x21d2},
{"arrowdbldown",0x21d3},{"arrowdblboth",0x21d4},{"universal",0x2200},{"partialdiff",0x2202},{"existential",0x2203},
{"emptyset",0x2205},{"Delta",0x2206},{"gradient",0x2207},{"element",0x2208},{"notelement",0x2209},
{"suchthat",0x220b},{"product",0x220f},{"summation",0x2211},{"minus",0x2212},{"asteriskmath",0x2217},
{"radical",0x221a},{"proportional",0x221d},{"infinity",0x221e},{"angle",0x2220},{"logicaland",0x2227},
{"logicalor",0x2228},{"intersection",0x2229},{"union",0x222a},{"integral",0x222b},{"therefore",0x2234},
{"similar",0x223c},{"congruent",0x2245},{"approxequal",0x2248},{"notequal",0x2260},{"equivalence",0x2261},
{"lessequal",0x2264},{"greaterequal",0x2265},{"propersubset",0x2282},{"propersuperset",0x2283},
{"notsubset",0x2284},{"reflexsubset",0x2286},{"reflexsuperset",0x2287},{"circleplus",0x2295},
{"circlemultiply",0x2297},{"perpendicular",0x22a5},{"dotmath",0x22c5},{"integraltp",0x2320},{"integralbt",0x2321},
{"angleleft",0x2329},{"angleright",0x232a},{"lozenge",0x25ca},{"spade",0x2660},{"club",0x2663},{"heart",0x2665},
{"diamond",0x2666},{"ff",0xfb00},{"fi",0xfb01},{"fl",0xfb02},{"ffi",0xfb03},{"ffl",0xfb04},
{"nbspace",0xa0},{"sfthyphen",0xad},{"overscore",0xaf},{"middot",0xb7},{"Tcedilla",0x162},{"tcedilla",0x163},
{"Dslash",0x110},{"dmacron",0x111},{"increment",0x2206},{"nonbreakingspace",0xa0},{"Germandbls",0x1e9e},
{"visiblespace",0x2423},{"check",0x2713},{"star",0x22c6},{"circle",0x25cb},{"square",0x25a1},{"triangleright",0x25b7}
};
#define NNAMES ((int)(sizeof names / sizeof *names))

static const char *const letters[52] = {
    "A","B","C","D","E","F","G","H","I","J","K","L","M","N","O","P","Q","R","S","T","U","V","W","X","Y","Z",
    "a","b","c","d","e","f","g","h","i","j","k","l","m","n","o","p","q","r","s","t","u","v","w","x","y","z" };

static uint32_t hexn(const char *s, int min, int max) {
    uint32_t v = 0; int n = 0;
    for (; *s && *s != '.' && *s != '_'; s++, n++) {
        int c = *s, d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0 || n >= max) return 0;
        v = v * 16 + (uint32_t)d;
    }
    return n >= min ? v : 0;
}
const char *glyph_name(uint32_t u, int *from) {
    while (*from < NNAMES) if (names[(*from)++].u == u) return names[*from - 1].n;
    return NULL;
}
uint32_t glyph_unicode(const char *s) {
    if (!s || !*s || *s == '.') return 0;
    if (!s[1]) return (uint8_t)s[0];
    for (int i = 0; i < NNAMES; i++) if (!strcmp(names[i].n, s)) return names[i].u;
    if (s[0] == 'u' && s[1] == 'n' && s[2] == 'i') { uint32_t v = hexn(s + 3, 4, 4); if (v) return v; }
    if (s[0] == 'u') { uint32_t v = hexn(s + 1, 4, 6); if (v) return v; }
    const char *dot = strchr(s, '.');              /* "a.sc", "one.oldstyle" */
    if (dot && dot - s < 40) {
        char t[41];
        memcpy(t, s, (size_t)(dot - s)); t[dot - s] = 0;
        return glyph_unicode(t);
    }
    return 0;
}
static const char *name_of(uint32_t u) {
    if (u >= 'A' && u <= 'Z') return letters[u - 'A'];
    if (u >= 'a' && u <= 'z') return letters[u - 'a' + 26];
    for (int i = 0; i < NNAMES; i++) if (names[i].u == u) return names[i].n;
    return NULL;
}

/* Upper halves; the lower half is ASCII with the exceptions below. */
static const uint16_t win[32] = {
    0x20ac,0x2022,0x201a,0x192,0x201e,0x2026,0x2020,0x2021,0x2c6,0x2030,0x160,0x2039,0x152,0x2022,0x17d,0x2022,
    0x2022,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,0x2dc,0x2122,0x161,0x203a,0x153,0x2022,0x17e,0x178 };
static const uint16_t mac[128] = {
    0xc4,0xc5,0xc7,0xc9,0xd1,0xd6,0xdc,0xe1,0xe0,0xe2,0xe4,0xe3,0xe5,0xe7,0xe9,0xe8,
    0xea,0xeb,0xed,0xec,0xee,0xef,0xf1,0xf3,0xf2,0xf4,0xf6,0xf5,0xfa,0xf9,0xfb,0xfc,
    0x2020,0xb0,0xa2,0xa3,0xa7,0x2022,0xb6,0xdf,0xae,0xa9,0x2122,0xb4,0xa8,0x2260,0xc6,0xd8,
    0x221e,0xb1,0x2264,0x2265,0xa5,0xb5,0x2202,0x2211,0x220f,0x3c0,0x222b,0xaa,0xba,0x2126,0xe6,0xf8,
    0xbf,0xa1,0xac,0x221a,0x192,0x2248,0x2206,0xab,0xbb,0x2026,0x20,0xc0,0xc3,0xd5,0x152,0x153,
    0x2013,0x2014,0x201c,0x201d,0x2018,0x2019,0xf7,0x25ca,0xff,0x178,0x2044,0xa4,0x2039,0x203a,0xfb01,0xfb02,
    0x2021,0xb7,0x201a,0x201e,0x2030,0xc2,0xca,0xc1,0xcb,0xc8,0xcd,0xce,0xcf,0xcc,0xd3,0xd4,
    0,0xd2,0xda,0xdb,0xd9,0x131,0x2c6,0x2dc,0xaf,0x2d8,0x2d9,0x2da,0xb8,0x2dd,0x2db,0x2c7 };
static const uint16_t std[96] = {  /* from 0xa0 */
    0,0xa1,0xa2,0xa3,0x2044,0xa5,0x192,0xa7,0xa4,0x27,0x201c,0xab,0x2039,0x203a,0xfb01,0xfb02,
    0,0x2013,0x2020,0x2021,0xb7,0,0xb6,0x2022,0x201a,0x201e,0x201d,0xbb,0x2026,0x2030,0,0xbf,
    0,0x60,0xb4,0x2c6,0x2dc,0xaf,0x2d8,0x2d9,0xa8,0,0x2da,0xb8,0,0x2dd,0x2db,0x2c7,
    0x2014,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0xc6,0,0xaa,0,0,0,0,0x141,0xd8,0x152,0xba,0,0,0,0,
    0,0xe6,0,0,0,0x131,0,0,0x142,0xf8,0x153,0xdf,0,0,0,0 };
static const uint16_t sym[224] = { /* from 0x20 */
    0x20,0x21,0x2200,0x23,0x2203,0x25,0x26,0x220b,0x28,0x29,0x2217,0x2b,0x2c,0x2212,0x2e,0x2f,
    0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,
    0x2245,0x391,0x392,0x3a7,0x394,0x395,0x3a6,0x393,0x397,0x399,0x3d1,0x39a,0x39b,0x39c,0x39d,0x39f,
    0x3a0,0x398,0x3a1,0x3a3,0x3a4,0x3a5,0x3c2,0x3a9,0x39e,0x3a8,0x396,0x5b,0x2234,0x5d,0x22a5,0x5f,
    0,0x3b1,0x3b2,0x3c7,0x3b4,0x3b5,0x3c6,0x3b3,0x3b7,0x3b9,0x3d5,0x3ba,0x3bb,0x3bc,0x3bd,0x3bf,
    0x3c0,0x3b8,0x3c1,0x3c3,0x3c4,0x3c5,0x3d6,0x3c9,0x3be,0x3c8,0x3b6,0x7b,0x7c,0x7d,0x223c,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0x20ac,0x3d2,0x2032,0x2264,0x2044,0x221e,0x192,0x2663,0x2666,0x2665,0x2660,0x2194,0x2190,0x2191,0x2192,0x2193,
    0xb0,0xb1,0x2033,0x2265,0xd7,0x221d,0x2202,0x2022,0xf7,0x2260,0x2261,0x2248,0x2026,0,0,0x21b5,
    0x2135,0x2111,0x211c,0x2118,0x2297,0x2295,0x2205,0x2229,0x222a,0x2283,0x2287,0x2284,0x2282,0x2286,0x2208,0x2209,
    0x2220,0x2207,0xae,0xa9,0x2122,0x220f,0x221a,0x22c5,0xac,0x2227,0x2228,0x21d4,0x21d0,0x21d1,0x21d2,0x21d3,
    0x25ca,0x2329,0xae,0xa9,0x2122,0x2211,0,0,0,0,0,0,0,0,0,0,
    0,0x232a,0x222b,0x2320,0,0x2321,0,0,0,0,0,0,0,0,0,0 };

const char *encoding_name(const char *enc, int c) {
    uint32_t u = 0;
    if (c < 32 || c > 255) return NULL;
    if (!strcmp(enc, "Symbol")) u = sym[c - 32];
    else if (c == 127) u = 0;
    else if (c < 127) {
        u = (uint32_t)c;
        if (!strcmp(enc, "StandardEncoding")) { if (c == 0x27) u = 0x2019; else if (c == 0x60) u = 0x2018; }
    }
    else if (!strcmp(enc, "WinAnsiEncoding")) u = c < 160 ? win[c - 128] : c == 160 ? 0x20 : c == 173 ? 0x2d : (uint32_t)c;
    else if (!strcmp(enc, "MacRomanEncoding")) u = mac[c - 128];
    else if (c >= 160) u = std[c - 160];
    return u ? name_of(u) : NULL;
}

/* The 391 predefined CFF strings, separated by spaces. */
static const char cffstr[] =
".notdef space exclam quotedbl numbersign dollar percent ampersand quoteright parenleft parenright asterisk plus "
"comma hyphen period slash zero one two three four five six seven eight nine colon semicolon less equal greater "
"question at A B C D E F G H I J K L M N O P Q R S T U V W X Y Z bracketleft backslash bracketright asciicircum "
"underscore quoteleft a b c d e f g h i j k l m n o p q r s t u v w x y z braceleft bar braceright asciitilde "
"exclamdown cent sterling fraction yen florin section currency quotesingle quotedblleft guillemotleft "
"guilsinglleft guilsinglright fi fl endash dagger daggerdbl periodcentered paragraph bullet quotesinglbase "
"quotedblbase quotedblright guillemotright ellipsis perthousand questiondown grave acute circumflex tilde macron "
"breve dotaccent dieresis ring cedilla hungarumlaut ogonek caron emdash AE ordfeminine Lslash Oslash OE "
"ordmasculine ae dotlessi lslash oslash oe germandbls onesuperior logicalnot mu trademark Eth onehalf plusminus "
"Thorn onequarter divide brokenbar degree thorn threequarters twosuperior registered minus eth multiply "
"threesuperior copyright Aacute Acircumflex Adieresis Agrave Aring Atilde Ccedilla Eacute Ecircumflex Edieresis "
"Egrave Iacute Icircumflex Idieresis Igrave Ntilde Oacute Ocircumflex Odieresis Ograve Otilde Scaron Uacute "
"Ucircumflex Udieresis Ugrave Yacute Ydieresis Zcaron aacute acircumflex adieresis agrave aring atilde ccedilla "
"eacute ecircumflex edieresis egrave iacute icircumflex idieresis igrave ntilde oacute ocircumflex odieresis "
"ograve otilde scaron uacute ucircumflex udieresis ugrave yacute ydieresis zcaron exclamsmall Hungarumlautsmall "
"dollaroldstyle dollarsuperior ampersandsmall Acutesmall parenleftsuperior parenrightsuperior twodotenleader "
"onedotenleader zerooldstyle oneoldstyle twooldstyle threeoldstyle fouroldstyle fiveoldstyle sixoldstyle "
"sevenoldstyle eightoldstyle nineoldstyle commasuperior threequartersemdash periodsuperior questionsmall "
"asuperior bsuperior centsuperior dsuperior esuperior isuperior lsuperior msuperior nsuperior osuperior "
"rsuperior ssuperior tsuperior ff ffi ffl parenleftinferior parenrightinferior Circumflexsmall hyphensuperior "
"Gravesmall Asmall Bsmall Csmall Dsmall Esmall Fsmall Gsmall Hsmall Ismall Jsmall Ksmall Lsmall Msmall Nsmall "
"Osmall Psmall Qsmall Rsmall Ssmall Tsmall Usmall Vsmall Wsmall Xsmall Ysmall Zsmall colonmonetary onefitted "
"rupiah Tildesmall exclamdownsmall centoldstyle Lslashsmall Scaronsmall Zcaronsmall Dieresissmall Brevesmall "
"Caronsmall Dotaccentsmall Macronsmall figuredash hypheninferior Ogoneksmall Ringsmall Cedillasmall "
"questiondownsmall oneeighth threeeighths fiveeighths seveneighths onethird twothirds zerosuperior foursuperior "
"fivesuperior sixsuperior sevensuperior eightsuperior ninesuperior zeroinferior oneinferior twoinferior "
"threeinferior fourinferior fiveinferior sixinferior seveninferior eightinferior nineinferior centinferior "
"dollarinferior periodinferior commainferior Agravesmall Aacutesmall Acircumflexsmall Atildesmall Adieresissmall "
"Aringsmall AEsmall Ccedillasmall Egravesmall Eacutesmall Ecircumflexsmall Edieresissmall Igravesmall "
"Iacutesmall Icircumflexsmall Idieresissmall Ethsmall Ntildesmall Ogravesmall Oacutesmall Ocircumflexsmall "
"Otildesmall Odieresissmall OEsmall Oslashsmall Ugravesmall Uacutesmall Ucircumflexsmall Udieresissmall "
"Yacutesmall Thornsmall Ydieresissmall 001.000 001.001 001.002 001.003 Black Bold Book Light Medium Regular "
"Roman Semibold ";

const char *cff_std_string(int sid) {
    static char pool[sizeof cffstr];
    static const char *tab[400];
    static int n;
    if (!n) {
        memcpy(pool, cffstr, sizeof cffstr);
        for (char *p = pool; *p && n < 400; ) {
            char *e = strchr(p, ' ');
            tab[n++] = p;
            if (!e) break;
            *e = 0; p = e + 1;
        }
    }
    return sid >= 0 && sid < n ? tab[sid] : NULL;
}
