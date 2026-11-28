/* Copyright eswai <@eswai> / Satoru NAKAYA <@tor-nky>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include QMK_KEYBOARD_H
#include "naginata.h"

#include <string.h>

// naginata.hはextern宣言のみなので、実体はここで定義する
user_config_t naginata_config;

#define NG_MAX_KEYS 3

// 1打鍵(同時押しチャンク)を構成するキー列。
// 薙刀式の最大同時押しは3キー。新しいチャンクを開始する時点で手前の
// pendingを即確定出力するため、未確定チャンクは常に最大1個しか保持しない。
typedef struct {
  uint16_t keys[NG_MAX_KEYS]; // 押下順に格納されたキーコード列
  uint8_t  count;             // 現在のキー数(0..NG_MAX_KEYS)
} NGChord;

static bool is_naginata = false; // 薙刀式がオンかオフか
static uint8_t naginata_layer = 0; // NG_*を配置しているレイヤー番号
static uint16_t ngon_keys[2]; // 薙刀式をオンにするキー(通常HJ)
static uint16_t ngoff_keys[2]; // 薙刀式をオフにするキー(通常FG)
static NGChord pending; // 未確定の同時押しチャンク(常に最大1個)
static uint32_t pressed_keys; // 押しているキーのビットをたてる
static int8_t n_pressed_keys; // 押しているキーの数
static uint16_t last_press_time; // 最後に押した文字キーの押下時刻
static uint16_t last_pressed_kc; // 最後に押した文字キーのキーコード
static bool defer_flush; // 候補1件の確定出力をNG_MIN_OVERLAP_MS経過まで保留中
static bool last_was_renzoku; // pendingが連続シフトで結合されたものか

// 31キーを32bitの各ビットに割り当てる
#define B_Q    (1UL<<0)
#define B_W    (1UL<<1)
#define B_E    (1UL<<2)
#define B_R    (1UL<<3)
#define B_T    (1UL<<4)

#define B_Y    (1UL<<5)
#define B_U    (1UL<<6)
#define B_I    (1UL<<7)
#define B_O    (1UL<<8)
#define B_P    (1UL<<9)

#define B_A    (1UL<<10)
#define B_S    (1UL<<11)
#define B_D    (1UL<<12)
#define B_F    (1UL<<13)
#define B_G    (1UL<<14)

#define B_H    (1UL<<15)
#define B_J    (1UL<<16)
#define B_K    (1UL<<17)
#define B_L    (1UL<<18)
#define B_SCLN (1UL<<19)

#define B_Z    (1UL<<20)
#define B_X    (1UL<<21)
#define B_C    (1UL<<22)
#define B_V    (1UL<<23)
#define B_B    (1UL<<24)

#define B_N    (1UL<<25)
#define B_M    (1UL<<26)
#define B_COMM (1UL<<27)
#define B_DOT  (1UL<<28)
#define B_SLSH (1UL<<29)

#define B_SHFT (1UL<<30)

// キーコード(NG_Q..NG_SHFT2)をビットマスクに変換する。
// NG_Q..NG_SLSH(0..29)は1UL<<idx、NG_SHFT/NG_SHFT2(30..31)はどちらもB_SHFT。
// (NG_SHFT2単押しのEnter扱いのみng_type()で個別判定する)
static inline uint32_t ng_keybit(uint16_t kc) {
  uint8_t idx = (uint8_t)(kc - NG_Q); // NG_Qを0としたキー番号(0..31)
  return (idx >= 30) ? B_SHFT : (1UL << idx);
}

static inline bool chord_contains(const NGChord *c, uint16_t kc) {
  for (uint8_t i = 0; i < c->count; i++) {
    if (c->keys[i] == kc) return true;
  }
  return false;
}

static inline uint32_t chord_bits(const NGChord *c) {
  uint32_t bits = 0UL; // チャンク内キーのビット和
  for (uint8_t i = 0; i < c->count; i++) {
    bits |= ng_keybit(c->keys[i]);
  }
  return bits;
}

// 先押しシフト種別(6種類を1バイトで表現)
// S_NONEは押下順を問わない同時押し、それ以外は先頭に押されている必要があるシフト。
typedef enum {
  S_NONE = 0, // 同時押し(順不同)
  S_SHFT,     // Spaceシフト(先押し)
  S_DF,       // D+F 編集モード(先押し)
  S_CV,       // C+V 編集モード(先押し)
  S_JK,       // J+K 編集モード(先押し)
  S_MC,       // M+, 編集モード(先押し)
} ng_shift_t;

// 各シフト種別に対応するキービット集合
static const uint32_t shift_masks[] = {
  [S_NONE] = 0UL,
  [S_SHFT] = B_SHFT,
  [S_DF]   = B_D | B_F,
  [S_CV]   = B_C | B_V,
  [S_JK]   = B_J | B_K,
  [S_MC]   = B_M | B_COMM,
};

// 各シフト種別で先頭から何キーをシフト部(prefix)として扱うか
static const uint8_t shift_lens[] = {
  [S_NONE] = 0,
  [S_SHFT] = 1,
  [S_DF]   = 2,
  [S_CV]   = 2,
  [S_JK]   = 2,
  [S_MC]   = 2,
};

// 辞書アクション種別
typedef enum {
  ACT_KANA = 0,    // kana文字列をsend_stringで送出
  ACT_UC,          // kana文字列(UTF-8)をUnicode送出
  ACT_NG_ON,       // 薙刀式オン
  ACT_NG_OFF,      // 薙刀式オフ
  ACT_LEFT,        // ←
  ACT_RIGHT,       // →
  ACT_UP,          // ↑
  ACT_DOWN,        // ↓
  ACT_S_LEFT,      // +{←}
  ACT_S_RIGHT,     // +{→}
  ACT_S_UP,        // +{↑}
  ACT_S_DOWN,      // +{↓}
  ACT_S_LEFT7,     // +{← 7}
  ACT_S_RIGHT7,    // +{→ 7}
  ACT_S_UP7,       // +{↑ 7}
  ACT_S_DOWN7,     // +{↓ 7}
  ACT_HOME,        // Home
  ACT_END,         // End
  ACT_S_HOME,      // +{Home}
  ACT_S_END,       // +{End}
  ACT_SELECT_LINE, // {End}+{Home}
  ACT_DEL_TO_END,  // +{End}{BS}
  ACT_ENT_END,     // {Enter}{End}
  ACT_S_ESC3,      // +{Esc 3}
  ACT_CUT,         // ^x / ⌘x
  ACT_COPY,        // ^c / ⌘c
  ACT_PASTE,       // ^v / ⌘v
  ACT_UNDO,        // ^z / ⌘z
  ACT_REDO,        // ^y / ⇧⌘z
  ACT_SAVE,        // ^s / ⌘s
  ACT_KATAKANA,    // ^i / ^k
  ACT_HIRAGANA,    // ^u / ^j
  ACT_SAIHENKAN,   // 再変換
  ACT_EOF,         // ^{End} / ⌘↓
  ACT_ELLIPSIS,    // ……
  ACT_DASH,        // ――
  ACT_MCW,         // 　　　×　　　×　　　×{改行}
  ACT_MCE,         // {Home}{→}{End}{Del 2}{←}
  ACT_MCR,         // {Home}{改行}{Space 1}{←}
  ACT_MCD,         // {Home}{→}{End}{Del 4}{←}
  ACT_MCF,         // {Home}{改行}{Space 3}{←}
  ACT_MCG,         // {Space 3}
  ACT_MCC,         // 」{改行}
  ACT_MCV,         // 」{改行}「
  ACT_MCB,         // 」{改行}{Space}
} ng_action_t;

// カナ・編集変換テーブル (12バイト固定、パディングなし)
// - ACT_KANA: kanaにローマ字文字列(最大5文字+NUL)を格納
// - ACT_UC:   kanaに1文字全角記号のUTF-8(3バイト+NUL)を直接格納
// - その他:   ng_exec_action()のswitchで編集・カーソル操作を実行
typedef struct {
  uint32_t douji;   // 順不同の同時押しキービット集合
  uint8_t  shift;   // 先押しシフト種別(ng_shift_t)
  uint8_t  action;  // 実行アクション種別(ng_action_t)
  char     kana[6]; // ローマ字または1文字UTF-8記号(NUL終端)
} naginata_kanamap;

#define NG_KANA(s, d, k) { .douji = (d), .shift = (s), .action = ACT_KANA, .kana = (k) }
#define NG_UC(s, d, u)   { .douji = (d), .shift = (s), .action = ACT_UC,   .kana = (u) }
#define NG_ACT(s, d, a)  { .douji = (d), .shift = (s), .action = (a),      .kana = ""  }

// 内部関数の前方宣言
static void naginata_clear(void);
static void ng_type(const NGChord *);
static int count_kana_entries(const NGChord *, bool);
static void ng_send_unicode_string(const char *);
static void ng_send_unicode_string_P(const char *);

static const PROGMEM naginata_kanamap ngdickana[] = {
  // 単打
  NG_KANA(S_NONE, B_SHFT         , " "                     ),
  NG_KANA(S_NONE, B_W            , "ki"                    ), // き
  NG_KANA(S_NONE, B_E            , "te"                    ), // て
  NG_KANA(S_NONE, B_R            , "si"                    ), // し
  NG_ACT (S_NONE, B_T            , ACT_LEFT                ), // {←}
  NG_ACT (S_NONE, B_Y            , ACT_RIGHT               ), // {→}
  NG_KANA(S_NONE, B_U            , SS_TAP(X_BACKSPACE)     ), // {BS}
  NG_KANA(S_NONE, B_I            , "ru"                    ), // る
  NG_KANA(S_NONE, B_O            , "su"                    ), // す
  NG_KANA(S_NONE, B_P            , "he"                    ), // へ
  NG_KANA(S_NONE, B_A            , "ro"                    ), // ろ
  NG_KANA(S_NONE, B_S            , "ke"                    ), // け
  NG_KANA(S_NONE, B_D            , "to"                    ), // と
  NG_KANA(S_NONE, B_F            , "ka"                    ), // か
  NG_KANA(S_NONE, B_G            , "xtu"                   ), // っ
  NG_KANA(S_NONE, B_H            , "ku"                    ), // く
  NG_KANA(S_NONE, B_J            , "a"                     ), // あ
  NG_KANA(S_NONE, B_K            , "i"                     ), // い
  NG_KANA(S_NONE, B_L            , "u"                     ), // う
  NG_KANA(S_NONE, B_SCLN         , "-"                     ), // ー
  NG_KANA(S_NONE, B_Z            , "ho"                    ), // ほ
  NG_KANA(S_NONE, B_X            , "hi"                    ), // ひ
  NG_KANA(S_NONE, B_C            , "ha"                    ), // は
  NG_KANA(S_NONE, B_V            , "ko"                    ), // こ
  NG_KANA(S_NONE, B_B            , "so"                    ), // そ
  NG_KANA(S_NONE, B_N            , "ta"                    ), // た
  NG_KANA(S_NONE, B_M            , "na"                    ), // な
  NG_KANA(S_NONE, B_COMM         , "nn"                    ), // ん
  NG_KANA(S_NONE, B_DOT          , "ra"                    ), // ら
  NG_KANA(S_NONE, B_SLSH         , "re"                    ), // れ
  // センターシフト
  NG_KANA(S_SHFT, B_W            , "ne"                    ), // ね
  NG_KANA(S_SHFT, B_E            , "ri"                    ), // り
  NG_KANA(S_SHFT, B_R            , "me"                    ), // め
  NG_ACT (S_SHFT, B_T            , ACT_S_LEFT              ), // +{←}
  NG_ACT (S_SHFT, B_Y            , ACT_S_RIGHT             ), // +{→}
  NG_KANA(S_SHFT, B_U            , "sa"                    ), // さ
  NG_KANA(S_SHFT, B_I            , "yo"                    ), // よ
  NG_KANA(S_SHFT, B_O            , "e"                     ), // え
  NG_KANA(S_SHFT, B_P            , "yu"                    ), // ゆ
  NG_KANA(S_SHFT, B_A            , "se"                    ), // せ
  NG_KANA(S_SHFT, B_S            , "mi"                    ), // み
  NG_KANA(S_SHFT, B_D            , "ni"                    ), // に
  NG_KANA(S_SHFT, B_F            , "ma"                    ), // ま
  NG_KANA(S_SHFT, B_G            , "ti"                    ), // ち
  NG_KANA(S_SHFT, B_H            , "ya"                    ), // や
  NG_KANA(S_SHFT, B_J            , "no"                    ), // の
  NG_KANA(S_SHFT, B_K            , "mo"                    ), // も
  NG_KANA(S_SHFT, B_L            , "tu"                    ), // つ
  NG_KANA(S_SHFT, B_SCLN         , "hu"                    ), // ふ
  NG_KANA(S_SHFT, B_Z            , "ho"                    ), // ほ
  NG_KANA(S_SHFT, B_X            , "hi"                    ), // ひ
  NG_KANA(S_SHFT, B_C            , "wo"                    ), // を
  NG_KANA(S_SHFT, B_V            , ","SS_TAP(X_ENTER)      ), // 、{Enter}
  NG_KANA(S_SHFT, B_B            , "nu"                    ), // ぬ
  NG_KANA(S_SHFT, B_N            , "o"                     ), // お
  NG_KANA(S_SHFT, B_M            , "."SS_TAP(X_ENTER)      ), // 。{Enter}
  NG_KANA(S_SHFT, B_COMM         , "mu"                    ), // む
  NG_KANA(S_SHFT, B_DOT          , "wa"                    ), // わ
  NG_KANA(S_SHFT, B_SLSH         , "re"                    ), // れ
  // 濁音
  NG_KANA(S_NONE, B_F|B_U        , "za"                    ), // ざ
  NG_KANA(S_NONE, B_F|B_O        , "zu"                    ), // ず
  NG_KANA(S_NONE, B_F|B_P        , "be"                    ), // べ
  NG_KANA(S_NONE, B_F|B_H        , "gu"                    ), // ぐ
  NG_KANA(S_NONE, B_F|B_L        , "du"                    ), // づ
  NG_KANA(S_NONE, B_F|B_SCLN     , "bu"                    ), // ぶ
  NG_KANA(S_NONE, B_F|B_N        , "da"                    ), // だ
  NG_KANA(S_NONE, B_J|B_W        , "gi"                    ), // ぎ
  NG_KANA(S_NONE, B_J|B_E        , "de"                    ), // で
  NG_KANA(S_NONE, B_J|B_R        , "zi"                    ), // じ
  NG_KANA(S_NONE, B_J|B_A        , "ze"                    ), // ぜ
  NG_KANA(S_NONE, B_J|B_S        , "ge"                    ), // げ
  NG_KANA(S_NONE, B_J|B_D        , "do"                    ), // ど
  NG_KANA(S_NONE, B_J|B_F        , "ga"                    ), // が
  NG_KANA(S_NONE, B_J|B_G        , "di"                    ), // ぢ
  NG_KANA(S_NONE, B_J|B_Z        , "bo"                    ), // ぼ
  NG_KANA(S_NONE, B_J|B_X        , "bi"                    ), // び
  NG_KANA(S_NONE, B_J|B_C        , "ba"                    ), // ば
  NG_KANA(S_NONE, B_J|B_V        , "go"                    ), // ご
  NG_KANA(S_NONE, B_J|B_B        , "zo"                    ), // ぞ
  // 半濁音
  NG_KANA(S_NONE, B_V|B_P        , "pe"                    ), // ぺ
  NG_KANA(S_NONE, B_V|B_SCLN     , "pu"                    ), // ぷ
  NG_KANA(S_NONE, B_M|B_Z        , "po"                    ), // ぽ
  NG_KANA(S_NONE, B_M|B_X        , "pi"                    ), // ぴ
  NG_KANA(S_NONE, B_M|B_C        , "pa"                    ), // ぱ
  // 小書き
  NG_KANA(S_NONE, B_Q|B_I        , "xyo"                   ), // ょ
  NG_KANA(S_NONE, B_Q|B_O        , "xe"                    ), // ぇ
  NG_KANA(S_NONE, B_Q|B_P        , "xyu"                   ), // ゅ
  NG_KANA(S_NONE, B_Q|B_S        , "xke"                   ), // ヶ
  NG_KANA(S_NONE, B_Q|B_F        , "xka"                   ), // ヵ
  NG_KANA(S_NONE, B_Q|B_H        , "xya"                   ), // ゃ
  NG_KANA(S_NONE, B_Q|B_J        , "xa"                    ), // ぁ
  NG_KANA(S_NONE, B_Q|B_K        , "xi"                    ), // ぃ
  NG_KANA(S_NONE, B_Q|B_L        , "xu"                    ), // ぅ
  NG_KANA(S_NONE, B_Q|B_N        , "xo"                    ), // ぉ
  NG_KANA(S_NONE, B_Q|B_DOT      , "xwa"                   ), // ゎ
  // 清音拗音
  NG_KANA(S_NONE, B_H|B_W        , "kya"                   ), // きゃ
  NG_KANA(S_NONE, B_H|B_E        , "rya"                   ), // りゃ
  NG_KANA(S_NONE, B_H|B_R        , "sya"                   ), // しゃ
  NG_KANA(S_NONE, B_H|B_S        , "mya"                   ), // みゃ
  NG_KANA(S_NONE, B_H|B_D        , "nya"                   ), // にゃ
  NG_KANA(S_NONE, B_H|B_G        , "tya"                   ), // ちゃ
  NG_KANA(S_NONE, B_H|B_X        , "hya"                   ), // ひゃ
  NG_KANA(S_NONE, B_P|B_W        , "kyu"                   ), // きゅ
  NG_KANA(S_NONE, B_P|B_E        , "ryu"                   ), // りゅ
  NG_KANA(S_NONE, B_P|B_R        , "syu"                   ), // しゅ
  NG_KANA(S_NONE, B_P|B_S        , "myu"                   ), // みゅ
  NG_KANA(S_NONE, B_P|B_D        , "nyu"                   ), // にゅ
  NG_KANA(S_NONE, B_P|B_G        , "tyu"                   ), // ちゅ
  NG_KANA(S_NONE, B_P|B_X        , "hyu"                   ), // ひゅ
  NG_KANA(S_NONE, B_I|B_W        , "kyo"                   ), // きょ
  NG_KANA(S_NONE, B_I|B_E        , "ryo"                   ), // りょ
  NG_KANA(S_NONE, B_I|B_R        , "syo"                   ), // しょ
  NG_KANA(S_NONE, B_I|B_S        , "myo"                   ), // みょ
  NG_KANA(S_NONE, B_I|B_D        , "nyo"                   ), // にょ
  NG_KANA(S_NONE, B_I|B_G        , "tyo"                   ), // ちょ
  NG_KANA(S_NONE, B_I|B_X        , "hyo"                   ), // ひょ
  // 濁音・半濁音拗音
  NG_KANA(S_NONE, B_J|B_H|B_W    , "gya"                   ), // ぎゃ
  NG_KANA(S_NONE, B_J|B_H|B_R    , "zya"                   ), // じゃ
  NG_KANA(S_NONE, B_J|B_H|B_G    , "dya"                   ), // ぢゃ
  NG_KANA(S_NONE, B_J|B_H|B_X    , "bya"                   ), // びゃ
  NG_KANA(S_NONE, B_J|B_P|B_W    , "gyu"                   ), // ぎゅ
  NG_KANA(S_NONE, B_J|B_P|B_R    , "zyu"                   ), // じゅ
  NG_KANA(S_NONE, B_J|B_P|B_G    , "dyu"                   ), // ぢゅ
  NG_KANA(S_NONE, B_J|B_P|B_X    , "byu"                   ), // びゅ
  NG_KANA(S_NONE, B_J|B_I|B_W    , "gyo"                   ), // ぎょ
  NG_KANA(S_NONE, B_J|B_I|B_R    , "zyo"                   ), // じょ
  NG_KANA(S_NONE, B_J|B_I|B_G    , "dyo"                   ), // ぢょ
  NG_KANA(S_NONE, B_J|B_I|B_X    , "byo"                   ), // びょ
  NG_KANA(S_NONE, B_M|B_X|B_I    , "pyo"                   ), // ぴょ
  NG_KANA(S_NONE, B_M|B_X|B_P    , "pyu"                   ), // ぴゅ
  NG_KANA(S_NONE, B_M|B_X|B_H    , "pya"                   ), // ぴゃ
  // 外来音
  NG_KANA(S_NONE, B_M|B_E|B_P    , "texyu"                 ), // てゅ
  NG_KANA(S_NONE, B_M|B_E|B_K    , "thi"                   ), // てぃ
  NG_KANA(S_NONE, B_J|B_E|B_P    , "dhu"                   ), // でゅ
  NG_KANA(S_NONE, B_J|B_E|B_K    , "dhi"                   ), // でぃ
  NG_KANA(S_NONE, B_M|B_D|B_L    , "toxu"                  ), // とぅ
  NG_KANA(S_NONE, B_J|B_D|B_L    , "doxu"                  ), // どぅ
  NG_KANA(S_NONE, B_M|B_R|B_O    , "sye"                   ), // しぇ
  NG_KANA(S_NONE, B_M|B_G|B_O    , "tye"                   ), // ちぇ
  NG_KANA(S_NONE, B_J|B_R|B_O    , "zye"                   ), // じぇ
  NG_KANA(S_NONE, B_J|B_G|B_O    , "dye"                   ), // ぢぇ
  NG_KANA(S_NONE, B_V|B_SCLN|B_O , "fe"                    ), // ふぇ
  NG_KANA(S_NONE, B_V|B_SCLN|B_P , "fyu"                   ), // ふゅ
  NG_KANA(S_NONE, B_V|B_SCLN|B_J , "fa"                    ), // ふぁ
  NG_KANA(S_NONE, B_V|B_SCLN|B_K , "fi"                    ), // ふぃ
  NG_KANA(S_NONE, B_V|B_SCLN|B_N , "fo"                    ), // ふぉ
  NG_KANA(S_NONE, B_F|B_L|B_O    , "ve"                    ), // ヴぇ
  NG_KANA(S_NONE, B_F|B_L|B_P    , "vuxyu"                 ), // ヴゅ
  NG_KANA(S_NONE, B_F|B_L|B_J    , "va"                    ), // ヴぁ
  NG_KANA(S_NONE, B_F|B_L|B_K    , "vi"                    ), // ヴぃ
  NG_KANA(S_NONE, B_F|B_L|B_SCLN , "vu"                    ), // ヴ
  NG_KANA(S_NONE, B_F|B_L|B_N    , "vo"                    ), // ヴぉ
  NG_KANA(S_NONE, B_V|B_L|B_O    , "we"                    ), // うぇ
  NG_KANA(S_NONE, B_V|B_L|B_K    , "wi"                    ), // うぃ
  NG_KANA(S_NONE, B_V|B_L|B_N    , "uxo"                   ), // うぉ
  NG_KANA(S_NONE, B_V|B_K|B_O    , "ixe"                   ), // いぇ
  NG_KANA(S_NONE, B_V|B_L|B_J    , "tsa"                   ), // つぁ
  NG_KANA(S_NONE, B_V|B_H|B_O    , "kuxe"                  ), // くぇ
  NG_KANA(S_NONE, B_V|B_H|B_J    , "kuxa"                  ), // くぁ
  NG_KANA(S_NONE, B_V|B_H|B_K    , "kuxi"                  ), // くぃ
  NG_KANA(S_NONE, B_V|B_H|B_N    , "kuxo"                  ), // くぉ
  NG_KANA(S_NONE, B_V|B_H|B_DOT  , "kuxwa"                 ), // くゎ
  NG_KANA(S_NONE, B_F|B_H|B_O    , "guxe"                  ), // ぐぇ
  NG_KANA(S_NONE, B_F|B_H|B_J    , "guxa"                  ), // ぐぁ
  NG_KANA(S_NONE, B_F|B_H|B_K    , "guxi"                  ), // ぐぃ
  NG_KANA(S_NONE, B_F|B_H|B_N    , "guxo"                  ), // ぐぉ
  NG_KANA(S_NONE, B_F|B_H|B_DOT  , "guxwa"                 ), // ぐゎ
  // オン/オフ・Enter
  NG_ACT (S_NONE, B_H|B_J        , ACT_NG_ON               ), // {vkF2}
  NG_ACT (S_SHFT, B_H|B_J        , ACT_NG_ON               ), // {vkF2}
  NG_ACT (S_NONE, B_G|B_F        , ACT_NG_OFF              ), // {vk1D}
  NG_ACT (S_SHFT, B_G|B_F        , ACT_NG_OFF              ), // {vk1D}
  NG_KANA(S_NONE, B_V|B_M        , SS_TAP(X_ENTER)         ), // {Enter}
  NG_KANA(S_SHFT, B_V|B_M        , SS_TAP(X_ENTER)         ), // {Enter}
  // 編集モード DF
  NG_ACT (S_DF,   B_Y            , ACT_HOME                ), // {Home}
  NG_ACT (S_DF,   B_U            , ACT_DEL_TO_END          ), // +{End}{BS}
  NG_ACT (S_DF,   B_I            , ACT_SAIHENKAN           ), // {vk1Csc079}
  NG_KANA(S_DF,   B_O            , SS_TAP(X_DELETE)        ), // {Del}
  NG_ACT (S_DF,   B_P            , ACT_S_ESC3              ), // +{Esc 3}
  NG_ACT (S_DF,   B_H            , ACT_ENT_END             ), // {Enter}{End}
  NG_ACT (S_DF,   B_J            , ACT_UP                  ), // {↑}
  NG_ACT (S_DF,   B_K            , ACT_S_UP                ), // +{↑}
  NG_ACT (S_DF,   B_L            , ACT_S_UP7               ), // +{↑ 7}
  NG_ACT (S_DF,   B_SCLN         , ACT_KATAKANA            ), // ^i
  NG_ACT (S_DF,   B_N            , ACT_END                 ), // {End}
  NG_ACT (S_DF,   B_M            , ACT_DOWN                ), // {↓}
  NG_ACT (S_DF,   B_COMM         , ACT_S_DOWN              ), // +{↓}
  NG_ACT (S_DF,   B_DOT          , ACT_S_DOWN7             ), // +{↓ 7}
  NG_ACT (S_DF,   B_SLSH         , ACT_HIRAGANA            ), // ^u
  // 編集モード JK
  NG_ACT (S_JK,   B_Q            , ACT_EOF                 ), // ^{End}
  NG_UC  (S_JK,   B_W            , "／"                    ), // ／{改行}
  NG_ACT (S_JK,   B_R            , ACT_SAVE                ), // ^s
  NG_KANA(S_JK,   B_T            , SS_TAP(X_SLASH)         ), // ・
  NG_ACT (S_JK,   B_A            , ACT_ELLIPSIS            ), // ……{改行}
  NG_UC  (S_JK,   B_S            , "『"                    ), // 『{改行}
  NG_UC  (S_JK,   B_D            , "？"                    ), // ？{改行}
  NG_UC  (S_JK,   B_F            , "「"                    ), // 「{改行}
  NG_UC  (S_JK,   B_G            , "（"                    ), // （{改行}
  NG_ACT (S_JK,   B_Z            , ACT_DASH                ), // ――{改行}
  NG_UC  (S_JK,   B_X            , "』"                    ), // 』{改行}
  NG_UC  (S_JK,   B_C            , "！"                    ), // ！{改行}
  NG_UC  (S_JK,   B_V            , "」"                    ), // 」{改行}
  NG_UC  (S_JK,   B_B            , "）"                    ), // ）{改行}
  // 編集モード CV
  NG_ACT (S_CV,   B_Y            , ACT_S_HOME              ), // +{Home}
  NG_ACT (S_CV,   B_U            , ACT_CUT                 ), // ^x
  NG_ACT (S_CV,   B_I            , ACT_SAIHENKAN           ), // {vk1Csc079}
  NG_ACT (S_CV,   B_O            , ACT_PASTE               ), // ^v
  NG_ACT (S_CV,   B_P            , ACT_UNDO                ), // ^z
  NG_ACT (S_CV,   B_H            , ACT_COPY                ), // ^c
  NG_ACT (S_CV,   B_J            , ACT_LEFT                ), // {←}
  NG_ACT (S_CV,   B_K            , ACT_RIGHT               ), // {→}
  NG_ACT (S_CV,   B_L            , ACT_S_LEFT7             ), // +{← 7}
  NG_ACT (S_CV,   B_SCLN         , ACT_S_RIGHT7            ), // +{→ 7}
  NG_ACT (S_CV,   B_N            , ACT_S_END               ), // +{End}
  NG_ACT (S_CV,   B_M            , ACT_S_LEFT              ), // +{←}
  NG_ACT (S_CV,   B_COMM         , ACT_S_RIGHT             ), // +{→}
  NG_ACT (S_CV,   B_DOT          , ACT_SELECT_LINE         ), // {End}+{Home}
  NG_ACT (S_CV,   B_SLSH         , ACT_REDO                ), // ^y
  // 編集モード M,
  NG_UC  (S_MC,   B_Q            , "｜"                    ), // ｜{改行}
  NG_ACT (S_MC,   B_W            , ACT_MCW                 ), // 　　　×　　　×　　　×{改行}
  NG_ACT (S_MC,   B_E            , ACT_MCE                 ), // {Home}{→}{End}{Del 2}{←}
  NG_ACT (S_MC,   B_R            , ACT_MCR                 ), // {Home}{改行}{Space 1}{←}
  NG_UC  (S_MC,   B_T            , "○"                    ), // ○{改行}
  NG_UC  (S_MC,   B_A            , "《"                    ), // 《{改行}
  NG_UC  (S_MC,   B_S            , "【"                    ), // 【{改行}
  NG_ACT (S_MC,   B_D            , ACT_MCD                 ), // {Home}{→}{End}{Del 4}{←}
  NG_ACT (S_MC,   B_F            , ACT_MCF                 ), // {Home}{改行}{Space 3}{←}
  NG_ACT (S_MC,   B_G            , ACT_MCG                 ), // {Space 3}
  NG_UC  (S_MC,   B_Z            , "》"                    ), // 》{改行}
  NG_UC  (S_MC,   B_X            , "】"                    ), // 】{改行}
  NG_ACT (S_MC,   B_C            , ACT_MCC                 ), // 」{改行}
  NG_ACT (S_MC,   B_V            , ACT_MCV                 ), // 」{改行}「
  NG_ACT (S_MC,   B_B            , ACT_MCB                 ), // 」{改行}{Space}
};

// 薙刀式のレイヤー、オンオフするキー
void set_naginata(uint8_t layer, uint16_t *onk, uint16_t *offk) {
  naginata_layer = layer;
  ngon_keys[0] = *onk;
  ngon_keys[1] = *(onk+1);
  ngoff_keys[0] = *offk;
  ngoff_keys[1] = *(offk+1);

  pending.count = 0;

  naginata_config.raw = eeconfig_read_user();
  if (naginata_config.os != NG_WIN && naginata_config.os != NG_MAC && naginata_config.os != NG_LINUX) {
    naginata_config.os = NG_WIN;
    naginata_config.hid_sync_off = 0;
    eeconfig_update_user(naginata_config.raw);
  }
  ng_set_unicode_mode(naginata_config.os);
}

// 内部状態(フラグとレイヤー)だけを切り替える。ホストにはキーを送らない
static void ng_apply_state(bool on) {
  is_naginata = on;
  naginata_clear();
  if (on) {
    layer_on(naginata_layer);
  } else {
    layer_off(naginata_layer);
  }
}

// 薙刀式をオン
void naginata_on(void) {
  ng_apply_state(true);

  if (naginata_config.os == NG_MAC) {
    tap_code(KC_LANGUAGE_1); // かな
  } else {
    tap_code(KC_INTERNATIONAL_4); // 変換
  }
}

// 薙刀式をオフ
void naginata_off(void) {
  ng_apply_state(false);

  if (naginata_config.os == NG_MAC) {
    tap_code(KC_LANGUAGE_2); // 英数
  } else {
    tap_code(KC_INTERNATIONAL_5); // 無変換
  }
}

// ホストのIME状態に合わせる(Ishizukiからのraw HID通知で呼ばれる)。
// かな/英数のキーを送り返さないので、ホストとの間でループしない
void naginata_sync_state(bool on) {
  if (naginata_config.hid_sync_off) return;
  if (is_naginata == on) return;
  ng_apply_state(on);
}

void naginata_hid_sync_toggle(void) {
  naginata_config.hid_sync_off ^= 1;
  eeconfig_update_user(naginata_config.raw);
}

void naginata_set_hid_sync(bool enable) {
  naginata_config.hid_sync_off = enable ? 0 : 1;
  eeconfig_update_user(naginata_config.raw);
}

bool naginata_hid_sync_state(void) {
  return !naginata_config.hid_sync_off;
}

// 薙刀式のon/off状態を返す
bool naginata_state(void) {
  return is_naginata;
}

void switchOS(uint8_t os) {
  naginata_config.os = os;
  eeconfig_update_user(naginata_config.raw);
  ng_set_unicode_mode(naginata_config.os);
}

void ng_set_unicode_mode(uint8_t os) {
  switch (os) {
    case NG_WIN:
      set_unicode_input_mode(UNICODE_MODE_WINCOMPOSE);
      break;
    case NG_MAC:
      set_unicode_input_mode(UNICODE_MODE_MACOS);
      break;
    case NG_LINUX:
      set_unicode_input_mode(UNICODE_MODE_LINUX);
      break;
  }
}

void ng_show_os(void) {
  switch (naginata_config.os) {
    case NG_WIN:
      send_string("win");
      break;
    case NG_MAC:
      send_string("mac");
      break;
    case NG_LINUX:
      send_string("linux");
      break;
  }
#ifdef RAW_ENABLE
  send_string(naginata_hid_sync_state() ? "/hid" : "/nohid");
#endif
}

static void ng_send_unicode_string(const char *str) {
  switch (naginata_config.os) {
    case NG_LINUX:
      tap_code(KC_INTERNATIONAL_5);
      send_unicode_string(str);
      tap_code(KC_INTERNATIONAL_4);
      break;
    case NG_WIN:
      send_unicode_string(str);
      tap_code(KC_ENT);
      break;
    case NG_MAC: // Ishizukiが必要(naginata_v18_okと同じUnicode入力方式)
      send_unicode_string(str);
      break;
  }
}

#define MAX_STRLEN 40
static void ng_send_unicode_string_P(const char *pstr) {
  if (strlen_P(pstr) > MAX_STRLEN) return;
  char str[MAX_STRLEN + 1]; // PROGMEMからRAMへ展開する一時バッファ
  strcpy_P(str, pstr);
  ng_send_unicode_string(str);
}

// modifierが押されたら薙刀式レイヤーをオフしてベースレイヤーに戻す
static int n_modifier = 0; // 現在押下中の修飾キー数

static bool process_modifier(uint16_t keycode, keyrecord_t *record) {
  if (IS_MODIFIER_KEYCODE(keycode) || IS_QK_MOD_TAP(keycode)) {
    if (record->event.pressed) {
      n_modifier++;
      layer_off(naginata_layer);
    } else {
      n_modifier--;
      if (n_modifier <= 0) {
        n_modifier = 0;
        layer_on(naginata_layer);
      }
    }
    return true;
  }
  return false;
}

static uint16_t fghj_buf = 0; // 押しているJかKのキーコード
static uint8_t nkeypress = 0; // 同時にキーを押している数

// 薙刀式の起動処理(容量が大きいCOMBOを使わない)
static bool enable_naginata(uint16_t keycode, keyrecord_t *record) {
  if (record->event.pressed) {
    nkeypress++;
    // 1キー目、JKの前に他のキーを押していないこと
    if (fghj_buf == 0 && nkeypress == 1) {
      if (keycode == ngon_keys[0] || keycode == ngon_keys[1] || keycode == ngoff_keys[0] || keycode == ngoff_keys[1]) {
        fghj_buf = keycode;
        return false;
      }
    } else {
      if ((keycode == ngon_keys[0] && fghj_buf == ngon_keys[1]) ||
          (keycode == ngon_keys[1] && fghj_buf == ngon_keys[0])) {
        naginata_on();
        fghj_buf = 0;
        nkeypress = 0;
        return false;
      } else if ((keycode == ngoff_keys[0] && fghj_buf == ngoff_keys[1]) ||
          (keycode == ngoff_keys[1] && fghj_buf == ngoff_keys[0])) {
        naginata_off();
        fghj_buf = 0;
        nkeypress = 0;
        return false;
      } else {
        if (fghj_buf > 0) tap_code(fghj_buf); // 1キー目を出力
        fghj_buf = 0;
        nkeypress = 0;
        return true; // 2キー目はQMKにまかせる
      }
    }
  } else {
    nkeypress = 0;
    if (fghj_buf > 0) {
      tap_code(fghj_buf);
      fghj_buf = 0;

      // Shift + Jで、先にShiftを外した場合にShiftがリリースされない不具合対策
      if (IS_MODIFIER_KEYCODE(keycode)) {
        unregister_code(keycode);
      } else if (IS_QK_MOD_TAP(keycode)) {
        uint8_t mods = QK_MOD_TAP_GET_MODS(keycode); // Mod-Tapに埋め込まれた5bit修飾情報
        bool is_right = (mods & 0x10) != 0;          // bit4が1なら右側の修飾キー
        if (mods & MOD_LCTL)
          unregister_code(is_right ? KC_RIGHT_CTRL : KC_LEFT_CTRL);
        if (mods & MOD_LSFT)
          unregister_code(is_right ? KC_RIGHT_SHIFT : KC_LEFT_SHIFT);
        if (mods & MOD_LALT)
          unregister_code(is_right ? KC_RIGHT_ALT : KC_LEFT_ALT);
        if (mods & MOD_LGUI)
          unregister_code(is_right ? KC_RIGHT_GUI : KC_LEFT_GUI);
      }
      return false;
    }
  }

  fghj_buf = 0;
  return true;
}

// バッファをクリアする
static void naginata_clear(void) {
  pending.count = 0;
  n_modifier = 0;
  nkeypress = 0;
  fghj_buf = 0;
  pressed_keys = 0;
  n_pressed_keys = 0;
  last_press_time = 0;
  last_pressed_kc = 0;
  defer_flush = false;
  last_was_renzoku = false;
}

// 未確定チャンクを確定出力して空にする。
// ng_type()内でnaginata_on/offが呼ばれても再入しないよう、先にpendingを空にする。
static void flush_pending(void) {
  if (pending.count == 0) return;
  NGChord chord = pending; // pendingをクリアする前に出力対象を退避
  pending.count = 0;
  defer_flush = false;
  ng_type(&chord);
}

// 連続シフトの補完処理。
// 編集モード(DF/CV/JK/M,)やSpace・濁音キー(F/V/J/M)を押しっぱなしのまま
// 2文字目以降を押したとき、すでに前の文字で消費されたシフトキー群を
// pressed_keysから補完してchordの先頭に付け直す。
static bool try_renzoku_shift(NGChord *chord, uint16_t keycode) {
  // 連続シフト対象のキー組(2キーシフトを優先して先に判定する)
  static const uint16_t rs[9][2] = {
    {NG_D, NG_F}, {NG_C, NG_V}, {NG_J, NG_K}, {NG_M, NG_COMM},
    {NG_SHFT, 0}, {NG_F, 0}, {NG_V, 0}, {NG_J, 0}, {NG_M, 0},
  };
  uint32_t current = chord_bits(chord); // 補完前のchordが持つビット集合

  for (uint8_t i = 0; i < sizeof(rs) / sizeof(rs[0]); i++) {
    uint32_t mask = ng_keybit(rs[i][0]) | (rs[i][1] ? ng_keybit(rs[i][1]) : 0UL); // 判定対象のシフトキービット
    // 該当シフトが押されていない、またはすでにchordに含まれているなら即スキップ
    if ((pressed_keys & mask) != mask || (current & mask) == mask) continue;
    // 今押されたキー自身がシフト側の一部なら補完対象外
    if (rs[i][0] == keycode || rs[i][1] == keycode) continue;

    // [シフトキー群, 現在のchord...] を組み立てて辞書に完全一致するか確認
    NGChord cand = { .count = 0 }; // 連続シフト補完後の候補チャンク
    cand.keys[cand.count++] = rs[i][0];
    if (rs[i][1]) cand.keys[cand.count++] = rs[i][1];
    if (cand.count + chord->count > NG_MAX_KEYS) continue;
    for (uint8_t j = 0; j < chord->count; j++) {
      cand.keys[cand.count++] = chord->keys[j];
    }

    if (count_kana_entries(&cand, true) > 0) {
      *chord = cand;
      return true;
    }
  }
  return false;
}

// 薙刀式のメイン入力ハンドラ(キーマップのprocess_record_userから呼ぶ)。
// 戻り値: false = 薙刀式側で処理・消費済み / true = QMKの通常キー処理へ渡す
//
// 処理の全体フロー:
//   1. 全キーの押下数カウンタ更新と、レイヤー状態の不整合補正
//   2. OS切替・設定キー(NGSW_*, NG_SHOS, NG_HIDS)の処理(オン/オフ共通)
//   3. 薙刀式オフ時はenable_naginata()へ委譲(HJ/FGによる起動・終了監視)
//   4. 修飾キーはベースレイヤーへ一時退避し、QMK本体の処理へ流す
//   5. 薙刀式キー(NG_Q..NG_SHFT2)の押下/離鍵をpendingチャンクで状態管理する
bool process_naginata(uint16_t keycode, keyrecord_t *record) {
  // 押下中の総キー数を追跡する。
  // レイヤー切替を跨いだ離鍵等でpressed_keysのビットが取り残されるのを防ぐため、
  // すべてのキーが離されたタイミングでpressed_keysを強制クリアする。
  if (record->event.pressed) {
    n_pressed_keys++;
  } else if (n_pressed_keys > 0) {
    n_pressed_keys--;
  }
  if (n_pressed_keys == 0) {
    pressed_keys = 0;
  }

  #if defined(CONSOLE_ENABLE)
    uprintf(">process_naginata pressed_keys=%lu, %d\n", pressed_keys, n_pressed_keys);
  #endif

  // まれに薙刀モードとレイヤー状態がずれることがあるため、毎回整合性を補正する:
  // - 修飾キー非押下時: is_naginataとnaginata_layerのオン/オフを一致させる
  // - 修飾キー押下時:   ショートカット入力を妨げないようnaginata_layerをオフに保つ
  if (n_modifier == 0 && is_naginata && !layer_state_is(naginata_layer))
    layer_on(naginata_layer);
  if (n_modifier == 0 && !is_naginata && layer_state_is(naginata_layer))
    layer_off(naginata_layer);
  if (n_modifier > 0 && layer_state_is(naginata_layer))
    layer_off(naginata_layer);

  // OS切り替え・設定キー(薙刀式のオン/オフに関わらず常に受け付ける)
  if (record->event.pressed) {
    switch (keycode) {
      case NGSW_WIN:
        switchOS(NG_WIN);
        return false;
      case NGSW_MAC:
        switchOS(NG_MAC);
        return false;
      case NGSW_LNX:
        switchOS(NG_LINUX);
        return false;
      case NG_SHOS:
        ng_show_os();
        return false;
      case NG_HIDS:
        naginata_hid_sync_toggle();
        return false;
    }
  }

  // 薙刀式オフ時は、通常キーを通しつつオン/オフ同時押し(HJ/FG)のみ監視する
  if (!is_naginata)
    return enable_naginata(keycode, record);

  // 修飾キー(Ctrl/Cmd/Alt/Shift, Mod-Tap)はレイヤーを一時オフしてQMK本体に任せる
  if (process_modifier(keycode, record))
    return true;

  // 薙刀式キー(NG_Q..NG_SHFT2)の同時押し・シフト・ロールオーバー処理
  if (keycode >= NG_Q && keycode <= NG_SHFT2) {
    if (record->event.pressed) {
      #if defined(CONSOLE_ENABLE)
        uprintf(">process_naginata pressed=%u pending.count=%u\n", keycode, pending.count);
      #endif

      // 現在押下中の薙刀式キー集合へこのキーのビットを立てる
      pressed_keys |= ng_keybit(keycode);

      // (1) 現在のpendingに結合するか、手前を確定して新しいチャンクを開始する
      if (keycode == NG_SHFT || keycode == NG_SHFT2) {
        // Spaceシフトは先押し専用(後置シフト禁止)のため、
        // 直前の文字キーと結合させず、必ず手前のpendingを確定してから新規開始する
        flush_pending();
        pending.keys[0] = keycode;
        pending.count = 1;
      } else {
        // ロールオーバー判定用に、最後に押した文字キーとその時刻を記録する
        last_pressed_kc = keycode;
        last_press_time = record->event.time;

        // 前のpendingに今回のキーを足したとき辞書に前方一致候補があるか調べる。
        // 例: pending=[F] に U を足すと [F, U]("ざ") がヒットするので結合する。
        //     pending=[F] に A を足しても候補0なので、[F]("か")を確定し [A] で開始する。
        // 同じキーの連打や最大キー数(3)超過は結合対象外とする。
        NGChord next = pending;  // 今回のキーを末尾に足した結合候補
        bool can_combine = false; // 結合候補が辞書の前方一致に存在するか
        if (pending.count > 0 && pending.count < NG_MAX_KEYS &&
            pending.keys[pending.count - 1] != keycode) {
          next.keys[next.count++] = keycode;
          can_combine = (count_kana_entries(&next, false) > 0);
        }

        if (can_combine) {
          pending = next;
        } else {
          flush_pending();
          pending.keys[0] = keycode;
          pending.count = 1;
        }
      }

      // (2) 押しっぱなしのシフトキー群があれば連続シフトとして先頭に補完する。
      // 例: D+Fを押したままJ(↑)を打って消費した後、続けてKを押すと[D, F, K](+↑)になる。
      // 連続シフト由来かどうかをlast_was_renzokuに保持し、離鍵時のロールオーバー誤分割を防ぐ。
      bool renzoku = try_renzoku_shift(&pending, keycode); // 連続シフトが適用されたか
      last_was_renzoku = renzoku;

      // (3) 候補が1件に確定した場合の出力判定
      // 戻り値が2(複数候補または3キー同時押しの途中)なら、次のキーや離鍵を待つため出力しない。
      if (count_kana_entries(&pending, false) == 1) {
        // 文字キー2打鍵の結合(例: F+U="ざ")は、重なり時間がNG_MIN_OVERLAP_MS未満なら
        // 離鍵時に個別打鍵("か"+BS)へ分割される可能性があるため、即出力せず保留する。
        // 閾値経過後はnaginata_task()が確定出力を行う。
        // 一方、Spaceシフト結合・3キー同時押し・連続シフトは分割対象外なので即出力する。
        uint8_t n_moji = 0; // pending内の文字キー数(Spaceシフトを除く)
        for (uint8_t i = 0; i < pending.count; i++) {
          if (pending.keys[i] != NG_SHFT && pending.keys[i] != NG_SHFT2) {
            n_moji++;
          }
        }
        if (NG_MIN_OVERLAP_MS > 0 && n_moji == 2 && !renzoku) {
          defer_flush = true;
        } else {
          flush_pending();
        }
      }

      #if defined(CONSOLE_ENABLE)
        uprintf("<process_naginata pressed=%u pending.count=%u\n", keycode, pending.count);
      #endif

    } else { // key release
      #if defined(CONSOLE_ENABLE)
        uprintf(">process_naginata released=%u pending.count=%u\n", keycode, pending.count);
      #endif

      // (1) ロールオーバー分割判定:
      // 文字キー2打鍵の結合中(pending.count == 2、連続シフト由来でない)に、
      // 先に押した方のキー(keycode != last_pressed_kc)が、後から押したキーの押下から
      // NG_MIN_OVERLAP_MS未満で離された場合は「同時押しではなく高速な連続打鍵」とみなし、
      // 1キー目だけを即出力して2キー目をpendingに残す。
      if (NG_MIN_OVERLAP_MS > 0 && pending.count == 2 && !last_was_renzoku &&
          keycode != NG_SHFT && keycode != NG_SHFT2 &&
          keycode != last_pressed_kc &&
          pending.keys[1] == last_pressed_kc &&
          chord_contains(&pending, keycode) &&
          TIMER_DIFF_16(record->event.time, last_press_time) < NG_MIN_OVERLAP_MS) {
        NGChord first = { .keys = { pending.keys[0] }, .count = 1 }; // 先に押された1キー目のみを切り出し
        pending.keys[0] = last_pressed_kc;
        pending.count = 1;
        defer_flush = false;
        ng_type(&first);
      }

      // (2) 離されたキーのビットをpressed_keysから落とす
      pressed_keys &= ~ng_keybit(keycode);

      // (3) 離鍵に伴う確定出力:
      // - すべての薙刀式キーが離された(pressed_keys == 0)なら、残っているpendingを確定出力する
      // - まだ他キーを押下中でも、候補が1件に確定していれば出力する。
      //   ただしdefer_flush保留中は、pendingと無関係な別キーの離鍵で早期確定させないよう、
      //   pending自身の構成キー(例: 後押しキーが先に離された場合)の離鍵時のみ確定を許す。
      if (pressed_keys == 0UL) {
        flush_pending();
      } else if (pending.count > 0 &&
                 (!defer_flush || chord_contains(&pending, keycode)) &&
                 count_kana_entries(&pending, false) == 1) {
        flush_pending();
      }

      #if defined(CONSOLE_ENABLE)
        uprintf("<process_naginata released=%u pending.count=%u\n", keycode, pending.count);
      #endif
    }
    return false;
  }

  // 薙刀式キー以外(Enter、矢印、レイヤーキーなど)はQMK本体の処理へ流す
  return true;
}

// 保留中の確定出力を、重なり閾値の経過後に行う(キーイベント外のタイマー処理)
void naginata_task(void) {
  if (defer_flush && timer_elapsed(last_press_time) >= NG_MIN_OVERLAP_MS) {
    defer_flush = false;
    if (pending.count > 0 && count_kana_entries(&pending, false) == 1) {
      flush_pending();
    }
  }
}

__attribute__((weak)) void housekeeping_task_user(void) {
  naginata_task();
}

// --- OS別・編集モード共通ヘルパー ---

// Win/LinuxとMacで異なるショートカットを1行で出し分ける
static void tap_os_key(uint16_t win_kc, uint16_t mac_kc) {
  tap_code16(naginata_config.os == NG_MAC ? mac_kc : win_kc);
}

// 同じキーを指定回数タップする
static void tap_repeat(uint8_t kc, uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    tap_code(kc);
  }
}

// Shiftを押した状態で指定キーを繰り返しタップする(範囲選択など)
static void tap_shifted(uint8_t kc, uint8_t count) {
  register_code(KC_LSFT);
  tap_repeat(kc, count);
  unregister_code(KC_LSFT);
}

static void ng_home(void) {
  tap_os_key(KC_HOME, LCTL(KC_A));
}

static void ng_end(void) {
  tap_os_key(KC_END, LCTL(KC_E));
}

static void ng_paste(void) {
  if (naginata_config.os == NG_MAC) {
    register_code(KC_LCMD);
    wait_ms(100);
    tap_code(KC_V);
    wait_ms(100);
    unregister_code(KC_LCMD);
    wait_ms(100);
  } else {
    tap_code16(LCTL(KC_V));
  }
}

static void ng_saihenkan(void) {
  if (naginata_config.os == NG_MAC) {
    tap_code(KC_LANGUAGE_1);
    tap_code(KC_LANGUAGE_1);
  } else {
    tap_code(KC_INT4);
  }
}

// 辞書アクションの実行
static void ng_exec_action(uint8_t action, const char *kana) {
  switch (action) {
    case ACT_KANA:
      send_string(kana);
      break;
    case ACT_UC:
      ng_send_unicode_string(kana);
      break;
    case ACT_NG_ON:
      naginata_on();
      break;
    case ACT_NG_OFF:
      naginata_off();
      break;
    case ACT_LEFT:
      tap_code(KC_LEFT);
      break;
    case ACT_RIGHT:
      tap_code(KC_RIGHT);
      break;
    case ACT_UP:
      tap_code(KC_UP);
      break;
    case ACT_DOWN:
      tap_code(KC_DOWN);
      break;
    case ACT_S_LEFT:
      tap_shifted(KC_LEFT, 1);
      break;
    case ACT_S_RIGHT:
      tap_shifted(KC_RIGHT, 1);
      break;
    case ACT_S_UP:
      tap_shifted(KC_UP, 1);
      break;
    case ACT_S_DOWN:
      tap_shifted(KC_DOWN, 1);
      break;
    case ACT_S_LEFT7:
      tap_shifted(KC_LEFT, 7);
      break;
    case ACT_S_RIGHT7:
      tap_shifted(KC_RIGHT, 7);
      break;
    case ACT_S_UP7:
      tap_shifted(KC_UP, 7);
      break;
    case ACT_S_DOWN7:
      tap_shifted(KC_DOWN, 7);
      break;
    case ACT_HOME:
      ng_home();
      break;
    case ACT_END:
      ng_end();
      break;
    case ACT_S_HOME:
      register_code(KC_LSFT);
      ng_home();
      unregister_code(KC_LSFT);
      break;
    case ACT_S_END:
      register_code(KC_LSFT);
      ng_end();
      unregister_code(KC_LSFT);
      break;
    case ACT_SELECT_LINE:
      ng_end();
      register_code(KC_LSFT);
      ng_home();
      unregister_code(KC_LSFT);
      break;
    case ACT_DEL_TO_END:
      register_code(KC_LSFT);
      ng_end();
      unregister_code(KC_LSFT);
      tap_code(KC_BSPC);
      break;
    case ACT_ENT_END:
      tap_code(KC_ENT);
      ng_end();
      break;
    case ACT_S_ESC3:
      tap_shifted(KC_ESC, 3);
      break;
    case ACT_CUT:
      tap_os_key(LCTL(KC_X), LCMD(KC_X));
      break;
    case ACT_COPY:
      tap_os_key(LCTL(KC_C), LCMD(KC_C));
      break;
    case ACT_PASTE:
      ng_paste();
      break;
    case ACT_UNDO:
      tap_os_key(LCTL(KC_Z), LCMD(KC_Z));
      break;
    case ACT_REDO:
      tap_os_key(LCTL(KC_Y), LSFT(LCMD(KC_Z)));
      break;
    case ACT_SAVE:
      tap_os_key(LCTL(KC_S), LCMD(KC_S));
      break;
    case ACT_KATAKANA:
      tap_os_key(LCTL(KC_I), LCTL(KC_K));
      break;
    case ACT_HIRAGANA:
      tap_os_key(LCTL(KC_U), LCTL(KC_J));
      break;
    case ACT_SAIHENKAN:
      ng_saihenkan();
      break;
    case ACT_EOF:
      tap_os_key(LCTL(KC_END), LCMD(KC_DOWN));
      break;
    case ACT_ELLIPSIS:
      ng_send_unicode_string_P(PSTR("……"));
      break;
    case ACT_DASH:
      ng_send_unicode_string_P(PSTR("――"));
      break;
    case ACT_MCW:
      ng_send_unicode_string_P(PSTR("　　　×　　　×　　　×"));
      tap_code(KC_ENT);
      break;
    case ACT_MCE:
      ng_home();
      tap_code(KC_RIGHT);
      ng_end();
      tap_repeat(KC_DEL, 2);
      tap_code(KC_LEFT);
      break;
    case ACT_MCR:
      ng_home();
      tap_code(KC_ENT);
      tap_code(KC_SPC);
      tap_code(KC_LEFT);
      break;
    case ACT_MCD:
      ng_home();
      tap_code(KC_RIGHT);
      ng_end();
      tap_repeat(KC_DEL, 4);
      tap_code(KC_LEFT);
      break;
    case ACT_MCF:
      ng_home();
      tap_code(KC_ENT);
      tap_repeat(KC_SPC, 3);
      tap_code(KC_LEFT);
      break;
    case ACT_MCG:
      tap_repeat(KC_SPC, 3);
      break;
    case ACT_MCC:
      ng_send_unicode_string_P(PSTR("」"));
      tap_code(KC_ENT);
      break;
    case ACT_MCV:
      ng_send_unicode_string_P(PSTR("」"));
      tap_code(KC_ENT);
      ng_send_unicode_string_P(PSTR("「"));
      break;
    case ACT_MCB:
      ng_send_unicode_string_P(PSTR("」"));
      tap_code(KC_ENT);
      tap_code(KC_SPC);
      break;
  }
}

// キー入力を辞書から引いて出力する
static void ng_type(const NGChord *chord) {
  #if defined(CONSOLE_ENABLE)
    uprintf(">ng_type count=%u\n", chord->count);
  #endif
  if (chord->count == 0) return;

  // 右親指シフト(NG_SHFT2)の単押しはSpaceではなくEnterとして出力する
  if (chord->count == 1 && chord->keys[0] == NG_SHFT2) {
    tap_code16(KC_ENT);
    return;
  }

  uint32_t keyset = chord_bits(chord); // 検索対象の全キービット和
  naginata_kanamap entry;              // PROGMEMから読み出す辞書エントリ
  for (uint16_t i = 0; i < sizeof(ngdickana) / sizeof(ngdickana[0]); i++) {
    memcpy_P(&entry, &ngdickana[i], sizeof(entry));
    if ((shift_masks[entry.shift] | entry.douji) == keyset) {
      ng_exec_action(entry.action, entry.kana);
      #if defined(CONSOLE_ENABLE)
        uprintf("<ng_type\n");
      #endif
      return;
    }
  }

  // 3キー同時押しの途中(例: M+Rは「しぇ(M+R+O)」の候補だがM+R単体の定義はない)で
  // 離鍵された場合など、完全一致しないときは末尾1キーを切り離して再帰的に変換する
  if (chord->count <= 1) return;
  NGChord head = *chord; // 末尾を除いた先頭側チャンク
  head.count--;
  NGChord tail = { .keys = { chord->keys[chord->count - 1] }, .count = 1 }; // 切り離した末尾1キー
  ng_type(&head);
  ng_type(&tail);

  #if defined(CONSOLE_ENABLE)
    uprintf("<ng_type\n");
  #endif
}

// 辞書内の完全一致数(exact_match=true)または前方一致候補数(exact_match=false)を返す(上限2)。
// 戻り値の意味:
//   0: 一致・候補なし(前のチャンクとは結合できない)
//   1: 候補が1件に確定(そのまま出力可能)
//   2: 複数候補あり、または続きのキー待ち(未完成なのでまだ確定しない)
static int count_kana_entries(const NGChord *chord, bool exact_match) {
  if (chord->count == 0 || chord->count > NG_MAX_KEYS) return 0;

  uint32_t k0 = ng_keybit(chord->keys[0]);                             // 1キー目のビット
  uint32_t k1 = (chord->count >= 2) ? ng_keybit(chord->keys[1]) : 0UL; // 2キー目のビット(なければ0)
  uint32_t k2 = (chord->count >= 3) ? ng_keybit(chord->keys[2]) : 0UL; // 3キー目のビット(なければ0)
  uint32_t all = k0 | k1 | k2;                                         // 入力チャンク全体のビット和

  int count = 0;          // 見つかった一致・候補の件数
  naginata_kanamap entry; // PROGMEMから読み出す辞書エントリ
  for (uint16_t i = 0; i < sizeof(ngdickana) / sizeof(ngdickana[0]); i++) {
    memcpy_P(&entry, &ngdickana[i], sizeof(entry));
    uint32_t smask = shift_masks[entry.shift]; // このエントリのシフト部ビット集合
    uint8_t slen = shift_lens[entry.shift];    // このエントリのシフト部キー数(0..2)

    // エントリのシフト長slenに応じて、押下順の先頭slenキーをシフト部(prefix)、
    // 残りを順不同の同時押し部(rest)に分けて照合する
    uint32_t prefix; // 入力の先頭slenキーのビット集合
    uint32_t rest;   // 入力の残りキーのビット集合
    if (slen == 0) {
      prefix = 0UL;
      rest = all;
    } else if (slen == 1) {
      prefix = k0;
      rest = k1 | k2;
    } else {
      prefix = k0 | k1;
      rest = k2;
    }

    if (exact_match) {
      if (prefix == smask && rest == entry.douji) {
        if (++count > 1) return count;
      }
    } else {
      // prefixがシフト部の部分集合かつrestが同時押し部の部分集合なら前方一致候補
      if ((prefix & ~smask) == 0UL && (rest & ~entry.douji) == 0UL) {
        // まだキーが足りない未完成候補(しぇ・編集モードの2キー目など)があれば即確定させない
        if (all != (smask | entry.douji)) return 2;
        if (++count > 1) return count;
      }
    }
  }

  return count;
}
