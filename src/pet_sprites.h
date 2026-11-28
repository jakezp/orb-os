#pragma once
// The Pet app's creatures, drawn for this firmware. Original art: nothing here is traced from
// or modelled on another game's characters (see pet_rules.h for why TamaPoke's could not come
// across). 16x16 pixel art, one string per row, scaled up whole-pixel by pet_view.cpp.
//
// Keys:  .  clear       k  outline     b  body       l  belly / light
//        a  accent      y  accent tip  e  eye        w  eye shine     m  mouth
// The colours behind b/l/a/y come from the line's palette below (and its rare palette), so
// one drawing serves both colourings. Eyes close by drawing 'e' as body with an outline
// along its lowest row; a mouth opens by drawing 'm' as dark.
#include <stdint.h>

namespace pet_art {

constexpr int W = 16, H = 16;

struct Palette { uint32_t body, light, accent, tip; };

// [line][rare]
static const Palette PALETTES[3][2] = {
    { { 0xF08A3C, 0xFFD9A0, 0xE8503A, 0xFFD23F },     // ember: orange, flame red and gold
      { 0x5A7CF0, 0xD6E0FF, 0x2FC6E8, 0xE8FBFF } },   //   rare: a blue flame
    { { 0x6CC070, 0xE4F4C0, 0x2E8B57, 0xF28DB2 },     // moss: green, leaves, pink blossom tips
      { 0xE0B84A, 0xFFF2C0, 0xA0702A, 0xFF7A5C } },   //   rare: autumn gold
    { { 0x4FA8E8, 0xD4F1FF, 0x1F5FA8, 0xFFFFFF },     // tide: blue, deep blue and foam
      { 0xB48CFF, 0xF0E4FF, 0x6A3FC8, 0xFFE0F8 } },   //   rare: violet
};
constexpr uint32_t OUTLINE = 0x24202A;
constexpr uint32_t EYE     = 0x1A1A22;
constexpr uint32_t SHINE   = 0xFFFFFF;
constexpr uint32_t MOUTH   = 0xC0485A;

typedef const char *const Sprite[H];

// ---- ember ----------------------------------------------------------------------------
static Sprite SPARKIT = {
    ".......y........",
    "......yaa.......",
    ".......aa.......",
    ".....kkkkkk.....",
    "....kbbbbbbk....",
    "...kbbbbbbbbk...",
    "...kbewbbewbk...",
    "...kbeebbeebk...",
    "...kbbbmmbbbkya.",
    "...kbllllllbkak.",
    "....kllllllkbk..",
    "....kbbkkbbkk...",
    "....kkk..kkk....",
    "................",
    "................",
    "................",
};
static Sprite EMBERTAIL = {
    "...k........k...",
    "..kak......kak..",
    "..kbbk....kbbk..",
    "..kbbbkkkkbbbk..",
    "..kbbbbbbbbbbk..",
    "..kbewbbbbewbk..",
    "..kbeebbbbeebk..",
    "..kbbbbmmbbbbk.y",
    "...kbbbbbbbbk.ya",
    "...kbllllllbk.ak",
    "..kbbllllllbbkak",
    "..kbbllllllbbbk.",
    "...kbbbbbbbbbk..",
    "...kbbk..kbbk...",
    "...kkkk..kkkk...",
    "................",
};
static Sprite CINDERMANE = {
    "...y.ya..ay.y...",
    "..yaaaaaaaaaay..",
    ".yaakkkkkkkkaay.",
    ".yakbbbbbbbbkay.",
    "yaakbewbbewbkaay",
    "yaakbeebbeebkaay",
    ".yakbbbmmbbbkay.",
    ".yaakbbbbbbkaay.",
    "..yakkbbbbkkay..",
    "...kbbllllbbk...",
    "..kbbllllllbbk..",
    "..kbbllllllbbk..",
    "..kbbbbbbbbbbk..",
    "..kbbk....kbbk..",
    "..kkkk....kkkk..",
    "................",
};

// ---- moss -----------------------------------------------------------------------------
static Sprite SPROUTLE = {
    "......aa.aa.....",
    ".....aaa.aaa....",
    "......aakaa.....",
    ".......kk.......",
    ".....kkkkkk.....",
    "....kbbbbbbk....",
    "...kbbbbbbbbk...",
    "...kbewbbewbk...",
    "...kbeebbeebk...",
    "...kbbbmmbbbk...",
    "...kbllllllbk...",
    "....kllllllk....",
    "....kbbkkbbk....",
    "....kkk..kkk....",
    "................",
    "................",
};
static Sprite FERNBACK = {
    "...a...aa...a...",
    "..aaa.aaaa.aaa..",
    "..aaaaaaaaaaaa..",
    ".aakkkkkkkkkkaa.",
    ".akbbbbbbbbbbka.",
    "..kbewbbbbewbk..",
    "..kbeebbbbeebk..",
    "..kbbbbmmbbbbk..",
    "...kbbbbbbbbk...",
    "..kbbllllllbbk..",
    ".kbbllllllllbbk.",
    ".kbbllllllllbbk.",
    "..kbbbbbbbbbbk..",
    "..kbbk....kbbk..",
    "..kkkk....kkkk..",
    "................",
};
static Sprite GROVEHORN = {
    ".y.a........a.y.",
    ".kak.a....a.kak.",
    "..kaka....akak..",
    "...kak....kak...",
    "....kkkkkkkk....",
    "...kbbbbbbbbk...",
    "..kbewbbbbewbk..",
    "..kbeebbbbeebk..",
    "..kbbbbbbbbbbk..",
    "...kbbbmmbbbk...",
    "..kkbllllllbkk..",
    ".kbbllllllllbbk.",
    ".kbbllllllllbbk.",
    ".kbbbbbbbbbbbbk.",
    "..kbbk....kbbk..",
    "..kkkk....kkkk..",
};

// ---- tide -----------------------------------------------------------------------------
static Sprite BUBBIT = {
    "................",
    ".......kk.......",
    "......kbbk......",
    ".....kbbwbk.....",
    "....kbbbbbbk....",
    "...kbbbbbbbbk...",
    "...kbewbbewbk...",
    "..kbbeebbeebbk..",
    "..kbbbbmmbbbbk..",
    "..kbllllllllbk..",
    "..kbllllllllbk..",
    "...kbllllllbk...",
    "....kkkkkkkk....",
    "................",
    "................",
    "................",
};
static Sprite SPLASHFIN = {
    "......kkk.......",
    ".....kaaak......",
    "....kbbbbbkk....",
    "...kbbbbbbbbk...",
    "..kbewbbbbbbbk..",
    "..kbeebbbbbbbbk.",
    "..kbbbbbbbbbbbkk",
    "..kmmbbbbbbbbkak",
    "...kllllllbbkaak",
    "...kllllllbbbkak",
    "..kakllllbbbbkk.",
    ".kaakkbbbbbbk...",
    ".kak..kkkkkk....",
    "..k.............",
    "................",
    "................",
};
static Sprite TIDECREST = {
    "..y..y..y.......",
    ".yay.yay.yay....",
    ".kakkkakkkak....",
    "kbbbbbbbbbbbk...",
    "kbewbbbbbbbbbk..",
    "kbeebbbbbbbbbbk.",
    "kbbbbbbbbbbbbbk.",
    "kmmmbbbbbbbbbbbk",
    ".kllllllbbbbbbbk",
    ".kllllllllbbbbbk",
    "..kllllllllbbbk.",
    "...kkkllllbbbk.k",
    "..kak.kkkkbbbkak",
    "..kaak...kkbbaak",
    "...kk......kkkk.",
    "................",
};

static const char *const *const FORMS[3][3] = {
    { SPARKIT,  EMBERTAIL, CINDERMANE },
    { SPROUTLE, FERNBACK,  GROVEHORN  },
    { BUBBIT,   SPLASHFIN, TIDECREST  },
};

// The egg: spotted in its line's accent, so a careful owner can guess what is in it.
static Sprite EGG = {
    "................",
    "......kkkk......",
    ".....kwlllk.....",
    "....kwllllak....",
    "....klllllaak...",
    "...kllaallllk...",
    "...klaaallllk...",
    "...kllallllak...",
    "...kllllllaak...",
    "...kllllllllk...",
    "...kllaallllk...",
    "....klaalllk....",
    ".....kllllk.....",
    "......kkkk......",
    "................",
    "................",
};
// Cracks drawn over the egg, one more row per warm (row, col pairs; -1 ends a step).
static const int8_t EGG_CRACKS[3][8] = {
    { 5, 8, 6, 7, -1 },
    { 7, 8, 8, 9, 7, 6, -1 },
    { 9, 7, 10, 8, 9, 10, -1 },
};

// 8x8 extras, drawn at half the creature's scale.
typedef const char *const Small[8];
static Small POOP = {
    "...k....",
    "..kbk...",
    "..kbbk..",
    ".kbbbbk.",
    ".kblbbk.",
    "kbbbbbbk",
    "kbbbblbk",
    ".kkkkkk.",
};
constexpr uint32_t POOP_BODY = 0x8A5A34, POOP_LIGHT = 0xC08A5A;
static Small HEART = {
    "........",
    ".kk..kk.",
    "kbbkkbbk",
    "kbwbbbbk",
    "kbbbbbbk",
    ".kbbbbk.",
    "..kbbk..",
    "...kk...",
};
constexpr uint32_t HEART_BODY = 0xF0506E;

}  // namespace pet_art
