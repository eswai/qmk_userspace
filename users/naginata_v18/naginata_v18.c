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
#include "nglist.h"
#include "nglistarray.h"
#include "naginata.h"

#include <string.h>

// 修正: naginata.hはextern宣言のみになったので、実体はここで定義する
user_config_t naginata_config;

static bool is_naginata = false; // 薙刀式がオンかオフか
static uint8_t naginata_layer = 0; // NG_*を配置しているレイヤー番号
static uint16_t ngon_keys[2]; // 薙刀式をオンにするキー(通常HJ)
static uint16_t ngoff_keys[2]; // 薙刀式をオフにするキー(通常FG)
static NGListArray nginput;
static uint32_t pressed_keys; // 押しているキーのビットをたてる
static int8_t n_pressed_keys; // 押しているキーの数
static uint16_t last_press_time; // 最後に押した文字キーの押下時刻
static uint16_t last_pressed_kc; // 最後に押した文字キーのキーコード
static bool defer_flush; // 候補1件の確定出力をNG_MIN_OVERLAP_MS経過まで保留中
static bool last_was_renzoku; // 末尾要素が連続シフトで結合されたものか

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

// キーコードとキービットの対応
// メモリ削減のため配列はNG_Qを0にしている
const uint32_t ng_key[] = {
  [NG_Q    - NG_Q]  = B_Q,
  [NG_W    - NG_Q]  = B_W,
  [NG_E    - NG_Q]  = B_E,
  [NG_R    - NG_Q]  = B_R,
  [NG_T    - NG_Q]  = B_T,

  [NG_Y    - NG_Q]  = B_Y,
  [NG_U    - NG_Q]  = B_U,
  [NG_I    - NG_Q]  = B_I,
  [NG_O    - NG_Q]  = B_O,
  [NG_P    - NG_Q]  = B_P,

  [NG_A    - NG_Q]  = B_A,
  [NG_S    - NG_Q]  = B_S,
  [NG_D    - NG_Q]  = B_D,
  [NG_F    - NG_Q]  = B_F,
  [NG_G    - NG_Q]  = B_G,

  [NG_H    - NG_Q]  = B_H,
  [NG_J    - NG_Q]  = B_J,
  [NG_K    - NG_Q]  = B_K,
  [NG_L    - NG_Q]  = B_L,
  [NG_SCLN - NG_Q]  = B_SCLN,

  [NG_Z    - NG_Q]  = B_Z,
  [NG_X    - NG_Q]  = B_X,
  [NG_C    - NG_Q]  = B_C,
  [NG_V    - NG_Q]  = B_V,
  [NG_B    - NG_Q]  = B_B,

  [NG_N    - NG_Q]  = B_N,
  [NG_M    - NG_Q]  = B_M,
  [NG_COMM - NG_Q]  = B_COMM,
  [NG_DOT  - NG_Q]  = B_DOT,
  [NG_SLSH - NG_Q]  = B_SLSH,

  [NG_SHFT - NG_Q]  = B_SHFT,
  [NG_SHFT2 - NG_Q] = B_SHFT,
};

// カナ変換テーブル
typedef struct {
  uint32_t shift;
  uint32_t douji;
  char kana[6];
  void (*func)(void);
} naginata_kanamap;

// 内部関数の前方宣言
static void ng_type(NGList *);
static void naginata_clear(void);
static int number_of_matches(NGList *);
static int number_of_candidates(NGList *);
static void ng_send_unicode_string_P(const char *);
static bool process_modifier(uint16_t, keyrecord_t *);
static bool enable_naginata(uint16_t, keyrecord_t *);

static void nofunc(void);

static void ng_cut(void);
static void ng_copy(void);
static void ng_paste(void);
static void ng_up(uint8_t);
static void ng_down(uint8_t);
static void ng_left(uint8_t);
static void ng_right(uint8_t);
static void ng_home(void);
static void ng_end(void);
static void ng_katakana(void);
static void ng_save(void);
static void ng_hiragana(void);
static void ng_redo(void);
static void ng_undo(void);
static void ng_saihenkan(void);
static void ng_eof(void);

static void ng_T(void);
static void ng_Y(void);
static void ng_ST(void);
static void ng_SY(void);

static void ngh_DFY(void);
static void ngh_DFU(void);
static void ngh_DFI(void);
static void ngh_DFP(void);
static void ngh_DFH(void);
static void ngh_DFJ(void);
static void ngh_DFK(void);
static void ngh_DFL(void);
static void ngh_DFSCLN(void);
static void ngh_DFN(void);
static void ngh_DFM(void);
static void ngh_DFCOMM(void);
static void ngh_DFDOT(void);
static void ngh_DFSLSH(void);
static void ngh_JKQ(void);
static void ngh_JKW(void);
static void ngh_JKR(void);
static void ngh_JKT(void);
static void ngh_JKA(void);
static void ngh_JKS(void);
static void ngh_JKD(void);
static void ngh_JKF(void);
static void ngh_JKG(void);
static void ngh_JKZ(void);
static void ngh_JKX(void);
static void ngh_JKC(void);
static void ngh_JKV(void);
static void ngh_JKB(void);
static void ngh_CVY(void);
static void ngh_CVU(void);
static void ngh_CVI(void);
static void ngh_CVO(void);
static void ngh_CVP(void);
static void ngh_CVH(void);
static void ngh_CVJ(void);
static void ngh_CVK(void);
static void ngh_CVL(void);
static void ngh_CVSCLN(void);
static void ngh_CVN(void);
static void ngh_CVM(void);
static void ngh_CVCOMM(void);
static void ngh_CVDOT(void);
static void ngh_CVSLSH(void);
static void ngh_MCQ(void);
static void ngh_MCW(void);
static void ngh_MCE(void);
static void ngh_MCR(void);
static void ngh_MCT(void);
static void ngh_MCA(void);
static void ngh_MCS(void);
static void ngh_MCD(void);
static void ngh_MCF(void);
static void ngh_MCG(void);
static void ngh_MCZ(void);
static void ngh_MCX(void);
static void ngh_MCC(void);
static void ngh_MCV(void);
static void ngh_MCB(void);


const PROGMEM naginata_kanamap ngdickana[] = {
  {.shift = 0UL        , .douji = B_SHFT         , .kana = " "                                           , .func = nofunc },
  {.shift = 0UL        , .douji = B_W            , .kana = "ki"                                          , .func = nofunc }, // き
  {.shift = 0UL        , .douji = B_E            , .kana = "te"                                          , .func = nofunc }, // て
  {.shift = 0UL        , .douji = B_R            , .kana = "si"                                          , .func = nofunc }, // し
  {.shift = 0UL        , .douji = B_T            , .kana = ""                                            , .func = ng_T }, // {←}
  {.shift = 0UL        , .douji = B_Y            , .kana = ""                                            , .func = ng_Y }, // {→}
  {.shift = 0UL        , .douji = B_U            , .kana = SS_TAP(X_BACKSPACE)                           , .func = nofunc }, // {BS}
  {.shift = 0UL        , .douji = B_I            , .kana = "ru"                                          , .func = nofunc }, // る
  {.shift = 0UL        , .douji = B_O            , .kana = "su"                                          , .func = nofunc }, // す
  {.shift = 0UL        , .douji = B_P            , .kana = "he"                                          , .func = nofunc }, // へ
  {.shift = 0UL        , .douji = B_A            , .kana = "ro"                                          , .func = nofunc }, // ろ
  {.shift = 0UL        , .douji = B_S            , .kana = "ke"                                          , .func = nofunc }, // け
  {.shift = 0UL        , .douji = B_D            , .kana = "to"                                          , .func = nofunc }, // と
  {.shift = 0UL        , .douji = B_F            , .kana = "ka"                                          , .func = nofunc }, // か
  {.shift = 0UL        , .douji = B_G            , .kana = "xtu"                                         , .func = nofunc }, // っ
  {.shift = 0UL        , .douji = B_H            , .kana = "ku"                                          , .func = nofunc }, // く
  {.shift = 0UL        , .douji = B_J            , .kana = "a"                                           , .func = nofunc }, // あ
  {.shift = 0UL        , .douji = B_K            , .kana = "i"                                           , .func = nofunc }, // い
  {.shift = 0UL        , .douji = B_L            , .kana = "u"                                           , .func = nofunc }, // う
  {.shift = 0UL        , .douji = B_SCLN         , .kana = "-"                                           , .func = nofunc }, // ー
  {.shift = 0UL        , .douji = B_Z            , .kana = "ho"                                          , .func = nofunc }, // ほ
  {.shift = 0UL        , .douji = B_X            , .kana = "hi"                                          , .func = nofunc }, // ひ
  {.shift = 0UL        , .douji = B_C            , .kana = "ha"                                          , .func = nofunc }, // は
  {.shift = 0UL        , .douji = B_V            , .kana = "ko"                                          , .func = nofunc }, // こ
  {.shift = 0UL        , .douji = B_B            , .kana = "so"                                          , .func = nofunc }, // そ
  {.shift = 0UL        , .douji = B_N            , .kana = "ta"                                          , .func = nofunc }, // た
  {.shift = 0UL        , .douji = B_M            , .kana = "na"                                          , .func = nofunc }, // な
  {.shift = 0UL        , .douji = B_COMM         , .kana = "nn"                                          , .func = nofunc }, // ん
  {.shift = 0UL        , .douji = B_DOT          , .kana = "ra"                                          , .func = nofunc }, // ら
  {.shift = 0UL        , .douji = B_SLSH         , .kana = "re"                                          , .func = nofunc }, // れ
  {.shift = B_SHFT     , .douji = B_W            , .kana = "ne"                                          , .func = nofunc }, // ね
  {.shift = B_SHFT     , .douji = B_E            , .kana = "ri"                                          , .func = nofunc }, // り
  {.shift = B_SHFT     , .douji = B_R            , .kana = "me"                                          , .func = nofunc }, // め
  {.shift = B_SHFT     , .douji = B_T            , .kana = ""                                            , .func = ng_ST }, // +{←}
  {.shift = B_SHFT     , .douji = B_Y            , .kana = ""                                            , .func = ng_SY }, // +{→}
  {.shift = B_SHFT     , .douji = B_U            , .kana = "sa"                                          , .func = nofunc }, // さ
  {.shift = B_SHFT     , .douji = B_I            , .kana = "yo"                                          , .func = nofunc }, // よ
  {.shift = B_SHFT     , .douji = B_O            , .kana = "e"                                           , .func = nofunc }, // え
  {.shift = B_SHFT     , .douji = B_P            , .kana = "yu"                                          , .func = nofunc }, // ゆ
  {.shift = B_SHFT     , .douji = B_A            , .kana = "se"                                          , .func = nofunc }, // せ
  {.shift = B_SHFT     , .douji = B_S            , .kana = "mi"                                          , .func = nofunc }, // み
  {.shift = B_SHFT     , .douji = B_D            , .kana = "ni"                                          , .func = nofunc }, // に
  {.shift = B_SHFT     , .douji = B_F            , .kana = "ma"                                          , .func = nofunc }, // ま
  {.shift = B_SHFT     , .douji = B_G            , .kana = "ti"                                          , .func = nofunc }, // ち
  {.shift = B_SHFT     , .douji = B_H            , .kana = "ya"                                          , .func = nofunc }, // や
  {.shift = B_SHFT     , .douji = B_J            , .kana = "no"                                          , .func = nofunc }, // の
  {.shift = B_SHFT     , .douji = B_K            , .kana = "mo"                                          , .func = nofunc }, // も
  {.shift = B_SHFT     , .douji = B_L            , .kana = "tu"                                          , .func = nofunc }, // つ
  {.shift = B_SHFT     , .douji = B_SCLN         , .kana = "hu"                                          , .func = nofunc }, // ふ
  {.shift = B_SHFT     , .douji = B_Z            , .kana = "ho"                                          , .func = nofunc }, // ほ
  {.shift = B_SHFT     , .douji = B_X            , .kana = "hi"                                          , .func = nofunc }, // ひ
  {.shift = B_SHFT     , .douji = B_C            , .kana = "wo"                                          , .func = nofunc }, // を
  {.shift = B_SHFT     , .douji = B_V            , .kana = ","SS_TAP(X_ENTER)                            , .func = nofunc }, // 、{Enter}
  {.shift = B_SHFT     , .douji = B_B            , .kana = "nu"                                          , .func = nofunc }, // ぬ
  {.shift = B_SHFT     , .douji = B_N            , .kana = "o"                                           , .func = nofunc }, // お
  {.shift = B_SHFT     , .douji = B_M            , .kana = "."SS_TAP(X_ENTER)                            , .func = nofunc }, // 。{Enter}
  {.shift = B_SHFT     , .douji = B_COMM         , .kana = "mu"                                          , .func = nofunc }, // む
  {.shift = B_SHFT     , .douji = B_DOT          , .kana = "wa"                                          , .func = nofunc }, // わ
  {.shift = B_SHFT     , .douji = B_SLSH         , .kana = "re"                                          , .func = nofunc }, // れ
  {.shift = 0UL        , .douji = B_F|B_U        , .kana = "za"                                          , .func = nofunc }, // ざ
  {.shift = 0UL        , .douji = B_F|B_O        , .kana = "zu"                                          , .func = nofunc }, // ず
  {.shift = 0UL        , .douji = B_F|B_P        , .kana = "be"                                          , .func = nofunc }, // べ
  {.shift = 0UL        , .douji = B_F|B_H        , .kana = "gu"                                          , .func = nofunc }, // ぐ
  {.shift = 0UL        , .douji = B_F|B_L        , .kana = "du"                                          , .func = nofunc }, // づ
  {.shift = 0UL        , .douji = B_F|B_SCLN     , .kana = "bu"                                          , .func = nofunc }, // ぶ
  {.shift = 0UL        , .douji = B_F|B_N        , .kana = "da"                                          , .func = nofunc }, // だ
  {.shift = 0UL        , .douji = B_J|B_W        , .kana = "gi"                                          , .func = nofunc }, // ぎ
  {.shift = 0UL        , .douji = B_J|B_E        , .kana = "de"                                          , .func = nofunc }, // で
  {.shift = 0UL        , .douji = B_J|B_R        , .kana = "zi"                                          , .func = nofunc }, // じ
  {.shift = 0UL        , .douji = B_J|B_A        , .kana = "ze"                                          , .func = nofunc }, // ぜ
  {.shift = 0UL        , .douji = B_J|B_S        , .kana = "ge"                                          , .func = nofunc }, // げ
  {.shift = 0UL        , .douji = B_J|B_D        , .kana = "do"                                          , .func = nofunc }, // ど
  {.shift = 0UL        , .douji = B_J|B_F        , .kana = "ga"                                          , .func = nofunc }, // が
  {.shift = 0UL        , .douji = B_J|B_G        , .kana = "di"                                          , .func = nofunc }, // ぢ
  {.shift = 0UL        , .douji = B_J|B_Z        , .kana = "bo"                                          , .func = nofunc }, // ぼ
  {.shift = 0UL        , .douji = B_J|B_X        , .kana = "bi"                                          , .func = nofunc }, // び
  {.shift = 0UL        , .douji = B_J|B_C        , .kana = "ba"                                          , .func = nofunc }, // ば
  {.shift = 0UL        , .douji = B_J|B_V        , .kana = "go"                                          , .func = nofunc }, // ご
  {.shift = 0UL        , .douji = B_J|B_B        , .kana = "zo"                                          , .func = nofunc }, // ぞ
  {.shift = 0UL        , .douji = B_V|B_P        , .kana = "pe"                                          , .func = nofunc }, // ぺ
  {.shift = 0UL        , .douji = B_V|B_SCLN     , .kana = "pu"                                          , .func = nofunc }, // ぷ
  {.shift = 0UL        , .douji = B_M|B_Z        , .kana = "po"                                          , .func = nofunc }, // ぽ
  {.shift = 0UL        , .douji = B_M|B_X        , .kana = "pi"                                          , .func = nofunc }, // ぴ
  {.shift = 0UL        , .douji = B_M|B_C        , .kana = "pa"                                          , .func = nofunc }, // ぱ
  {.shift = 0UL        , .douji = B_Q|B_I        , .kana = "xyo"                                         , .func = nofunc }, // ょ
  {.shift = 0UL        , .douji = B_Q|B_O        , .kana = "xe"                                          , .func = nofunc }, // ぇ
  {.shift = 0UL        , .douji = B_Q|B_P        , .kana = "xyu"                                         , .func = nofunc }, // ゅ
  {.shift = 0UL        , .douji = B_Q|B_S        , .kana = "xke"                                         , .func = nofunc }, // ヶ
  {.shift = 0UL        , .douji = B_Q|B_F        , .kana = "xka"                                         , .func = nofunc }, // ヵ
  {.shift = 0UL        , .douji = B_Q|B_H        , .kana = "xya"                                         , .func = nofunc }, // ゃ
  {.shift = 0UL        , .douji = B_Q|B_J        , .kana = "xa"                                          , .func = nofunc }, // ぁ
  {.shift = 0UL        , .douji = B_Q|B_K        , .kana = "xi"                                          , .func = nofunc }, // ぃ
  {.shift = 0UL        , .douji = B_Q|B_L        , .kana = "xu"                                          , .func = nofunc }, // ぅ
  {.shift = 0UL        , .douji = B_Q|B_N        , .kana = "xo"                                          , .func = nofunc }, // ぉ
  {.shift = 0UL        , .douji = B_Q|B_DOT      , .kana = "xwa"                                         , .func = nofunc }, // ゎ
  {.shift = 0UL        , .douji = B_H|B_W        , .kana = "kya"                                         , .func = nofunc }, // きゃ
  {.shift = 0UL        , .douji = B_H|B_E        , .kana = "rya"                                         , .func = nofunc }, // りゃ
  {.shift = 0UL        , .douji = B_H|B_R        , .kana = "sya"                                         , .func = nofunc }, // しゃ
  {.shift = 0UL        , .douji = B_H|B_S        , .kana = "mya"                                         , .func = nofunc }, // みゃ
  {.shift = 0UL        , .douji = B_H|B_D        , .kana = "nya"                                         , .func = nofunc }, // にゃ
  {.shift = 0UL        , .douji = B_H|B_G        , .kana = "tya"                                         , .func = nofunc }, // ちゃ
  {.shift = 0UL        , .douji = B_H|B_X        , .kana = "hya"                                         , .func = nofunc }, // ひゃ
  {.shift = 0UL        , .douji = B_P|B_W        , .kana = "kyu"                                         , .func = nofunc }, // きゅ
  {.shift = 0UL        , .douji = B_P|B_E        , .kana = "ryu"                                         , .func = nofunc }, // りゅ
  {.shift = 0UL        , .douji = B_P|B_R        , .kana = "syu"                                         , .func = nofunc }, // しゅ
  {.shift = 0UL        , .douji = B_P|B_S        , .kana = "myu"                                         , .func = nofunc }, // みゅ
  {.shift = 0UL        , .douji = B_P|B_D        , .kana = "nyu"                                         , .func = nofunc }, // にゅ
  {.shift = 0UL        , .douji = B_P|B_G        , .kana = "tyu"                                         , .func = nofunc }, // ちゅ
  {.shift = 0UL        , .douji = B_P|B_X        , .kana = "hyu"                                         , .func = nofunc }, // ひゅ
  {.shift = 0UL        , .douji = B_I|B_W        , .kana = "kyo"                                         , .func = nofunc }, // きょ
  {.shift = 0UL        , .douji = B_I|B_E        , .kana = "ryo"                                         , .func = nofunc }, // りょ
  {.shift = 0UL        , .douji = B_I|B_R        , .kana = "syo"                                         , .func = nofunc }, // しょ
  {.shift = 0UL        , .douji = B_I|B_S        , .kana = "myo"                                         , .func = nofunc }, // みょ
  {.shift = 0UL        , .douji = B_I|B_D        , .kana = "nyo"                                         , .func = nofunc }, // にょ
  {.shift = 0UL        , .douji = B_I|B_G        , .kana = "tyo"                                         , .func = nofunc }, // ちょ
  {.shift = 0UL        , .douji = B_I|B_X        , .kana = "hyo"                                         , .func = nofunc }, // ひょ
  {.shift = 0UL        , .douji = B_J|B_H|B_W    , .kana = "gya"                                         , .func = nofunc }, // ぎゃ
  {.shift = 0UL        , .douji = B_J|B_H|B_R    , .kana = "zya"                                         , .func = nofunc }, // じゃ
  {.shift = 0UL        , .douji = B_J|B_H|B_G    , .kana = "dya"                                         , .func = nofunc }, // ぢゃ
  {.shift = 0UL        , .douji = B_J|B_H|B_X    , .kana = "bya"                                         , .func = nofunc }, // びゃ
  {.shift = 0UL        , .douji = B_J|B_P|B_W    , .kana = "gyu"                                         , .func = nofunc }, // ぎゅ
  {.shift = 0UL        , .douji = B_J|B_P|B_R    , .kana = "zyu"                                         , .func = nofunc }, // じゅ
  {.shift = 0UL        , .douji = B_J|B_P|B_G    , .kana = "dyu"                                         , .func = nofunc }, // ぢゅ
  {.shift = 0UL        , .douji = B_J|B_P|B_X    , .kana = "byu"                                         , .func = nofunc }, // びゅ
  {.shift = 0UL        , .douji = B_J|B_I|B_W    , .kana = "gyo"                                         , .func = nofunc }, // ぎょ
  {.shift = 0UL        , .douji = B_J|B_I|B_R    , .kana = "zyo"                                         , .func = nofunc }, // じょ
  {.shift = 0UL        , .douji = B_J|B_I|B_G    , .kana = "dyo"                                         , .func = nofunc }, // ぢょ
  {.shift = 0UL        , .douji = B_J|B_I|B_X    , .kana = "byo"                                         , .func = nofunc }, // びょ
  {.shift = 0UL        , .douji = B_M|B_X|B_I    , .kana = "pyo"                                         , .func = nofunc }, // ぴょ
  {.shift = 0UL        , .douji = B_M|B_X|B_P    , .kana = "pyu"                                         , .func = nofunc }, // ぴゅ
  {.shift = 0UL        , .douji = B_M|B_X|B_H    , .kana = "pya"                                         , .func = nofunc }, // ぴゃ
  {.shift = 0UL        , .douji = B_M|B_E|B_P    , .kana = "texyu"                                       , .func = nofunc }, // てゅ
  {.shift = 0UL        , .douji = B_M|B_E|B_K    , .kana = "thi"                                         , .func = nofunc }, // てぃ
  {.shift = 0UL        , .douji = B_J|B_E|B_P    , .kana = "dhu"                                         , .func = nofunc }, // でゅ
  {.shift = 0UL        , .douji = B_J|B_E|B_K    , .kana = "dhi"                                         , .func = nofunc }, // でぃ
  {.shift = 0UL        , .douji = B_M|B_D|B_L    , .kana = "toxu"                                        , .func = nofunc }, // とぅ
  {.shift = 0UL        , .douji = B_J|B_D|B_L    , .kana = "doxu"                                        , .func = nofunc }, // どぅ
  {.shift = 0UL        , .douji = B_M|B_R|B_O    , .kana = "sye"                                         , .func = nofunc }, // しぇ
  {.shift = 0UL        , .douji = B_M|B_G|B_O    , .kana = "tye"                                         , .func = nofunc }, // ちぇ
  {.shift = 0UL        , .douji = B_J|B_R|B_O    , .kana = "zye"                                         , .func = nofunc }, // じぇ
  {.shift = 0UL        , .douji = B_J|B_G|B_O    , .kana = "dye"                                         , .func = nofunc }, // ぢぇ
  {.shift = 0UL        , .douji = B_V|B_SCLN|B_O , .kana = "fe"                                          , .func = nofunc }, // ふぇ
  {.shift = 0UL        , .douji = B_V|B_SCLN|B_P , .kana = "fyu"                                         , .func = nofunc }, // ふゅ
  {.shift = 0UL        , .douji = B_V|B_SCLN|B_J , .kana = "fa"                                          , .func = nofunc }, // ふぁ
  {.shift = 0UL        , .douji = B_V|B_SCLN|B_K , .kana = "fi"                                          , .func = nofunc }, // ふぃ
  {.shift = 0UL        , .douji = B_V|B_SCLN|B_N , .kana = "fo"                                          , .func = nofunc }, // ふぉ
  {.shift = 0UL        , .douji = B_F|B_L|B_O    , .kana = "ve"                                          , .func = nofunc }, // ヴぇ
  {.shift = 0UL        , .douji = B_F|B_L|B_P    , .kana = "vuxyu"                                       , .func = nofunc }, // ヴゅ
  {.shift = 0UL        , .douji = B_F|B_L|B_J    , .kana = "va"                                          , .func = nofunc }, // ヴぁ
  {.shift = 0UL        , .douji = B_F|B_L|B_K    , .kana = "vi"                                          , .func = nofunc }, // ヴぃ
  {.shift = 0UL        , .douji = B_F|B_L|B_SCLN , .kana = "vu"                                          , .func = nofunc }, // ヴ
  {.shift = 0UL        , .douji = B_F|B_L|B_N    , .kana = "vo"                                          , .func = nofunc }, // ヴぉ
  {.shift = 0UL        , .douji = B_V|B_L|B_O    , .kana = "we"                                          , .func = nofunc }, // うぇ
  {.shift = 0UL        , .douji = B_V|B_L|B_K    , .kana = "wi"                                          , .func = nofunc }, // うぃ
  {.shift = 0UL        , .douji = B_V|B_L|B_N    , .kana = "uxo"                                         , .func = nofunc }, // うぉ
  {.shift = 0UL        , .douji = B_V|B_K|B_O    , .kana = "ixe"                                         , .func = nofunc }, // いぇ
  {.shift = 0UL        , .douji = B_V|B_L|B_J    , .kana = "tsa"                                         , .func = nofunc }, // つぁ
  {.shift = 0UL        , .douji = B_V|B_H|B_O    , .kana = "kuxe"                                        , .func = nofunc }, // くぇ
  {.shift = 0UL        , .douji = B_V|B_H|B_J    , .kana = "kuxa"                                        , .func = nofunc }, // くぁ
  {.shift = 0UL        , .douji = B_V|B_H|B_K    , .kana = "kuxi"                                        , .func = nofunc }, // くぃ
  {.shift = 0UL        , .douji = B_V|B_H|B_N    , .kana = "kuxo"                                        , .func = nofunc }, // くぉ
  {.shift = 0UL        , .douji = B_V|B_H|B_DOT  , .kana = "kuxwa"                                       , .func = nofunc }, // くゎ
  {.shift = 0UL        , .douji = B_F|B_H|B_O    , .kana = "guxe"                                        , .func = nofunc }, // ぐぇ
  {.shift = 0UL        , .douji = B_F|B_H|B_J    , .kana = "guxa"                                        , .func = nofunc }, // ぐぁ
  {.shift = 0UL        , .douji = B_F|B_H|B_K    , .kana = "guxi"                                        , .func = nofunc }, // ぐぃ
  {.shift = 0UL        , .douji = B_F|B_H|B_N    , .kana = "guxo"                                        , .func = nofunc }, // ぐぉ
  {.shift = 0UL        , .douji = B_F|B_H|B_DOT  , .kana = "guxwa"                                       , .func = nofunc }, // ぐゎ
  {.shift = 0UL        , .douji = B_H|B_J        , .kana = ""                                            , .func = naginata_on }, // {vkF2}
  {.shift = B_SHFT     , .douji = B_H|B_J        , .kana = ""                                            , .func = naginata_on }, // {vkF2}
  {.shift = 0UL        , .douji = B_G|B_F        , .kana = ""                                            , .func = naginata_off }, // {vk1D}
  {.shift = B_SHFT     , .douji = B_G|B_F        , .kana = ""                                            , .func = naginata_off }, // {vk1D}
  {.shift = 0UL        , .douji = B_V|B_M        , .kana = SS_TAP(X_ENTER)                               , .func = nofunc }, // {Enter}
  {.shift = B_SHFT     , .douji = B_V|B_M        , .kana = SS_TAP(X_ENTER)                               , .func = nofunc }, // {Enter}
  {.shift = B_D|B_F    , .douji = B_Y            , .kana = ""                                            , .func = ngh_DFY }, // {Home}
  {.shift = B_D|B_F    , .douji = B_U            , .kana = ""                                            , .func = ngh_DFU }, // +{End}{BS}
  {.shift = B_D|B_F    , .douji = B_I            , .kana = ""                                            , .func = ngh_DFI }, // {vk1Csc079}
  {.shift = B_D|B_F    , .douji = B_O            , .kana = SS_TAP(X_DELETE)                              , .func = nofunc }, // {Del}
  {.shift = B_D|B_F    , .douji = B_P            , .kana = ""                                            , .func = ngh_DFP }, // +{Esc 3}
  {.shift = B_D|B_F    , .douji = B_H            , .kana = ""                                            , .func = ngh_DFH }, // {Enter}{End}
  {.shift = B_D|B_F    , .douji = B_J            , .kana = ""                                            , .func = ngh_DFJ }, // {↑}
  {.shift = B_D|B_F    , .douji = B_K            , .kana = ""                                            , .func = ngh_DFK }, // +{↑}
  {.shift = B_D|B_F    , .douji = B_L            , .kana = ""                                            , .func = ngh_DFL }, // +{↑ 7}
  {.shift = B_D|B_F    , .douji = B_SCLN         , .kana = ""                                            , .func = ngh_DFSCLN }, // ^i
  {.shift = B_D|B_F    , .douji = B_N            , .kana = ""                                            , .func = ngh_DFN }, // {End}
  {.shift = B_D|B_F    , .douji = B_M            , .kana = ""                                            , .func = ngh_DFM }, // {↓}
  {.shift = B_D|B_F    , .douji = B_COMM         , .kana = ""                                            , .func = ngh_DFCOMM }, // +{↓}
  {.shift = B_D|B_F    , .douji = B_DOT          , .kana = ""                                            , .func = ngh_DFDOT }, // +{↓ 7}
  {.shift = B_D|B_F    , .douji = B_SLSH         , .kana = ""                                            , .func = ngh_DFSLSH }, // ^u
  {.shift = B_J|B_K    , .douji = B_Q            , .kana = ""                                            , .func = ngh_JKQ }, // ^{End}
  {.shift = B_J|B_K    , .douji = B_W            , .kana = ""                                            , .func = ngh_JKW }, // ／{改行}
  {.shift = B_J|B_K    , .douji = B_R            , .kana = ""                                            , .func = ngh_JKR }, // ^s
  {.shift = B_J|B_K    , .douji = B_T            , .kana = ""                                            , .func = ngh_JKT }, // ・
  {.shift = B_J|B_K    , .douji = B_A            , .kana = ""                                            , .func = ngh_JKA }, // ……{改行}
  {.shift = B_J|B_K    , .douji = B_S            , .kana = ""                                            , .func = ngh_JKS }, // 『{改行}
  {.shift = B_J|B_K    , .douji = B_D            , .kana = ""                                            , .func = ngh_JKD }, // ？{改行}
  {.shift = B_J|B_K    , .douji = B_F            , .kana = ""                                            , .func = ngh_JKF }, // 「{改行}
  {.shift = B_J|B_K    , .douji = B_G            , .kana = ""                                            , .func = ngh_JKG }, // ({改行}
  {.shift = B_J|B_K    , .douji = B_Z            , .kana = ""                                            , .func = ngh_JKZ }, // ――{改行}
  {.shift = B_J|B_K    , .douji = B_X            , .kana = ""                                            , .func = ngh_JKX }, // 』{改行}
  {.shift = B_J|B_K    , .douji = B_C            , .kana = ""                                            , .func = ngh_JKC }, // ！{改行}
  {.shift = B_J|B_K    , .douji = B_V            , .kana = ""                                            , .func = ngh_JKV }, // 」{改行}
  {.shift = B_J|B_K    , .douji = B_B            , .kana = ""                                            , .func = ngh_JKB }, // ){改行}
  {.shift = B_C|B_V    , .douji = B_Y            , .kana = ""                                            , .func = ngh_CVY }, // +{Home}
  {.shift = B_C|B_V    , .douji = B_U            , .kana = ""                                            , .func = ngh_CVU }, // ^x
  {.shift = B_C|B_V    , .douji = B_I            , .kana = ""                                            , .func = ngh_CVI }, // {vk1Csc079}
  {.shift = B_C|B_V    , .douji = B_O            , .kana = ""                                            , .func = ngh_CVO }, // ^v
  {.shift = B_C|B_V    , .douji = B_P            , .kana = ""                                            , .func = ngh_CVP }, // ^z
  {.shift = B_C|B_V    , .douji = B_H            , .kana = ""                                            , .func = ngh_CVH }, // ^c
  {.shift = B_C|B_V    , .douji = B_J            , .kana = ""                                            , .func = ngh_CVJ }, // {←}
  {.shift = B_C|B_V    , .douji = B_K            , .kana = ""                                            , .func = ngh_CVK }, // {→}
  {.shift = B_C|B_V    , .douji = B_L            , .kana = ""                                            , .func = ngh_CVL }, // +{← 7}
  {.shift = B_C|B_V    , .douji = B_SCLN         , .kana = ""                                            , .func = ngh_CVSCLN }, // +{→ 7}
  {.shift = B_C|B_V    , .douji = B_N            , .kana = ""                                            , .func = ngh_CVN }, // +{End}
  {.shift = B_C|B_V    , .douji = B_M            , .kana = ""                                            , .func = ngh_CVM }, // +{←}
  {.shift = B_C|B_V    , .douji = B_COMM         , .kana = ""                                            , .func = ngh_CVCOMM }, // +{→}
  {.shift = B_C|B_V    , .douji = B_DOT          , .kana = ""                                            , .func = ngh_CVDOT }, // {End}+{Home}
  {.shift = B_C|B_V    , .douji = B_SLSH         , .kana = ""                                            , .func = ngh_CVSLSH }, // ^y
  {.shift = B_M|B_COMM , .douji = B_Q            , .kana = ""                                            , .func = ngh_MCQ }, // ｜{改行}
  {.shift = B_M|B_COMM , .douji = B_W            , .kana = ""                                            , .func = ngh_MCW }, // ×　　　×　　　×{改行 2}
  {.shift = B_M|B_COMM , .douji = B_E            , .kana = ""                                            , .func = ngh_MCE }, // {Home}{→}{End}{Del 2}{←}
  {.shift = B_M|B_COMM , .douji = B_R            , .kana = ""                                            , .func = ngh_MCR }, // {Home}{改行}{Space 1}{←}
  {.shift = B_M|B_COMM , .douji = B_T            , .kana = ""                                            , .func = ngh_MCT }, // ○{改行}
  {.shift = B_M|B_COMM , .douji = B_A            , .kana = ""                                            , .func = ngh_MCA }, // 《{改行}
  {.shift = B_M|B_COMM , .douji = B_S            , .kana = ""                                            , .func = ngh_MCS }, // 【{改行}
  {.shift = B_M|B_COMM , .douji = B_D            , .kana = ""                                            , .func = ngh_MCD }, // {Home}{→}{End}{Del 4}{←}
  {.shift = B_M|B_COMM , .douji = B_F            , .kana = ""                                            , .func = ngh_MCF }, // {Home}{改行}{Space 3}{←}
  {.shift = B_M|B_COMM , .douji = B_G            , .kana = ""                                            , .func = ngh_MCG }, // {Space 3}
  {.shift = B_M|B_COMM , .douji = B_Z            , .kana = ""                                            , .func = ngh_MCZ }, // 》{改行}
  {.shift = B_M|B_COMM , .douji = B_X            , .kana = ""                                            , .func = ngh_MCX }, // 】{改行}
  {.shift = B_M|B_COMM , .douji = B_C            , .kana = ""                                            , .func = ngh_MCC }, // 」{改行}{改行}
  {.shift = B_M|B_COMM , .douji = B_V            , .kana = ""                                            , .func = ngh_MCV }, // 」{改行}{改行}「{改行}
  {.shift = B_M|B_COMM , .douji = B_B            , .kana = ""                                            , .func = ngh_MCB }  // 」{改行}{改行}{Space}
};

// 薙刀式のレイヤー、オンオフするキー
void set_naginata(uint8_t layer, uint16_t *onk, uint16_t *offk) {
  naginata_layer = layer;
  ngon_keys[0] = *onk;
  ngon_keys[1] = *(onk+1);
  ngoff_keys[0] = *offk;
  ngoff_keys[1] = *(offk+1);

  initializeListArray(&nginput);

  naginata_config.raw = eeconfig_read_user();
  if (naginata_config.os != NG_WIN && naginata_config.os != NG_MAC && naginata_config.os != NG_LINUX) {
    naginata_config.os = NG_WIN;
    naginata_config.tategaki = 1;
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

void tategaki_toggle(void) {
  naginata_config.tategaki ^= 1;
  eeconfig_update_user(naginata_config.raw);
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
  if (naginata_config.tategaki) {
    send_string("/tate");
  } else {
    send_string("/yoko");
  }
#ifdef RAW_ENABLE
  if (naginata_hid_sync_state()) {
    send_string("/hid");
  } else {
    send_string("/nohid");
  }
#endif
}

#define MAX_STRLEN 40
static void ng_send_unicode_string_P(const char *pstr) {
  // 修正: 終端NUL分の1バイトを確保。以前はstr[MAX_STRLEN]でlen==MAX_STRLENの
  //       ときにstrcpy_Pがスタックを1バイト破壊していた
  if (strlen_P(pstr) > MAX_STRLEN) return;
  char str[MAX_STRLEN + 1];
  strcpy_P(str, pstr);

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

// modifierが押されたら薙刀式レイヤーをオフしてベースレイヤーに戻す
// get_mods()がうまく動かない
static int n_modifier = 0;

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
  // キープレス
  if (record->event.pressed) {
    nkeypress++;
    // 1キー目、JKの前に他のキーを押していないこと
    if (fghj_buf == 0 && nkeypress == 1) {
      // かなオンキーの場合
      if (keycode == ngon_keys[0] || keycode == ngon_keys[1] || keycode == ngoff_keys[0] || keycode == ngoff_keys[1]) {
        fghj_buf = keycode;
        return false;
      }
    // ２キー目
    } else {
      // ２キー目、１キー目、両方ともかなオンキー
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
      // ２キー目はかなオンキーではない
      } else {
        // 修正: fghj_bufが0のときtap_code(KC_NO)を送らないようガード
        if (fghj_buf > 0) tap_code(fghj_buf); // 1キー目を出力
        fghj_buf = 0;
        nkeypress = 0;
        return true; // 2キー目はQMKにまかせる
      }
    }
  } else {
    nkeypress = 0;
    // J/K単押しだった
    if (fghj_buf > 0) {
      tap_code(fghj_buf);
      fghj_buf = 0;

      // Shift + Jで、先にShiftを外した場合にShiftがリリースされない不具合対策
      if (IS_MODIFIER_KEYCODE(keycode)) {
        unregister_code(keycode);
      } else if (IS_QK_MOD_TAP(keycode)) {
        uint8_t mods = QK_MOD_TAP_GET_MODS(keycode);
        bool is_right = (mods & 0x10) != 0;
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
  initializeListArray(&nginput);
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

// 薙刀式の入力処理
bool process_naginata(uint16_t keycode, keyrecord_t *record) {

  if (record->event.pressed) {
    n_pressed_keys++;
  } else {
    if (n_pressed_keys > 0) {
      n_pressed_keys--;
    }
  }
  if (n_pressed_keys == 0)
    pressed_keys = 0;

  #if defined(CONSOLE_ENABLE)
      uprintf(">process_naginata pressed_keys=%lu, %d\n", pressed_keys, n_pressed_keys);
  #endif

  // まれに薙刀モードオンのまま、レイヤーがオフになることがあるので、対策
  if (n_modifier == 0 && is_naginata && !layer_state_is(naginata_layer))
    layer_on(naginata_layer);
  if (n_modifier == 0 && !is_naginata && layer_state_is(naginata_layer))
    layer_off(naginata_layer);
  if (n_modifier > 0 && layer_state_is(naginata_layer))
    layer_off(naginata_layer);

  // OS切り替え(UNICODE出力)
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
      case NG_TAYO:
        tategaki_toggle();
        return false;
      case NG_HIDS:
        naginata_hid_sync_toggle();
        return false;
    }
  }

  if (!is_naginata)
    // return true;
    return enable_naginata(keycode, record);

  if (process_modifier(keycode, record))
    return true;

  if (keycode >= NG_Q && keycode <= NG_SHFT2) {
    if (record->event.pressed) {
      #if defined(CONSOLE_ENABLE)
          uprintf(">process_naginata pressed=%u nginput.size=%u\n", keycode, nginput.size);
      #endif

      pressed_keys |= ng_key[keycode - NG_Q]; // キーの重ね合わせ

      if (keycode == NG_SHFT || keycode == NG_SHFT2) {
        NGList a;
        initializeList(&a);
        addToList(&a, keycode);
        addToListArray(&nginput, &a);
      } else {
        last_pressed_kc = keycode;
        last_press_time = record->event.time;
        NGList a;
        NGList b;
        bool added = false;
        if (nginput.size > 0) {
          copyList(&(nginput.elements[nginput.size - 1]), &a);
          copyList(&a, &b);
          added = addToList(&b, keycode);
        }

        // 前のキーとの同時押しの可能性があるなら前に足す
        // 同じキー連打を除外
        if (nginput.size > 0 && added && a.elements[a.size - 1] != keycode && number_of_candidates(&b) > 0) {
          removeFromListArrayAt(&nginput, nginput.size - 1);
          addToListArray(&nginput, &b);
        // 前のキーと同時押しはない
        } else {
          // 連続シフトではない
          NGList e;
          initializeList(&e);
          addToList(&e, keycode);
          addToListArray(&nginput, &e);
        }
      }

      // 連続シフト
      bool renzoku = false;
      static const uint16_t rs[10][2] = {{NG_D, NG_F}, {NG_C, NG_V}, {NG_J, NG_K}, {NG_M, NG_COMM}, {NG_SHFT, 0}, {NG_SHFT2, 0}, {NG_F, 0}, {NG_V, 0}, {NG_J, 0}, {NG_M, 0}};
      uint32_t keyset = 0UL;
      for (int i = 0; i < nginput.elements[nginput.size - 1].size; i++) {
        keyset |= ng_key[nginput.elements[nginput.size - 1].elements[i] - NG_Q];
      }
      for (int i = 0; i < 10; i++) {
        NGList rskc;
        initializeList(&rskc);
        addToList(&rskc, rs[i][0]);
        if (rs[i][1] > 0) {
          addToList(&rskc, rs[i][1]);
        }

        int c = includeList(&rskc, keycode);
        uint32_t brs = 0UL;
        for (int j = 0; j < rskc.size; j++) {
          brs |=  ng_key[rskc.elements[j] - NG_Q];
        }

        NGList l = nginput.elements[nginput.size - 1];
        for (int j = 0; j < l.size; j++) {
          addToList(&rskc, l.elements[j]);
        }

        if (c <  0 && ((brs & pressed_keys) == brs) &&  (keyset & brs) != brs && number_of_matches(&rskc) >  0) {
          nginput.elements[nginput.size - 1] = rskc;
          renzoku = true;
          break;
        }
      }
      last_was_renzoku = renzoku;

      if (nginput.size > 1) {
        ng_type(&(nginput.elements[0]));
        removeFromListArrayAt(&nginput, 0);
        defer_flush = false;
      } else if (number_of_candidates(&(nginput.elements[0])) == 1) {
        // 文字キー2打鍵の結合は、重なり時間が閾値未満なら個別打鍵に分割される
        // 可能性があるため、確定出力を保留する(naginata_taskで閾値経過後に出力)。
        // シフトキーとの結合・3キー同時押し・連続シフトは分割対象外なので即出力する
        int n_moji = 0;
        for (int i = 0; i < nginput.elements[0].size; i++) {
          if (nginput.elements[0].elements[i] != NG_SHFT && nginput.elements[0].elements[i] != NG_SHFT2) {
            n_moji++;
          }
        }
        if (NG_MIN_OVERLAP_MS > 0 && n_moji == 2 && !renzoku) {
          defer_flush = true;
        } else {
          ng_type(&(nginput.elements[0]));
          removeFromListArrayAt(&nginput, 0);
        }
      }

      #if defined(CONSOLE_ENABLE)
        uprintf("<process_naginata pressed=%u nginput.size=%u\n", keycode, nginput.size);
      #endif

    } else { // key release
      #if defined(CONSOLE_ENABLE)
          uprintf(">process_naginata released=%u nginput.size=%u\n", keycode, nginput.size);
      #endif

      // 先に押していた文字キーが、後から押した文字キーとの重なり閾値未満で
      // 離された場合(ロールオーバー)、同時押しではなく個別打鍵として分割する
      if (NG_MIN_OVERLAP_MS > 0 && nginput.size > 0 && !last_was_renzoku &&
          keycode != NG_SHFT && keycode != NG_SHFT2) {
        NGList *last = &(nginput.elements[nginput.size - 1]);
        if (last->size == 2 &&
            keycode != last_pressed_kc &&
            last->elements[last->size - 1] == last_pressed_kc &&
            includeList(last, keycode) >= 0 &&
            TIMER_DIFF_16(record->event.time, last_press_time) < NG_MIN_OVERLAP_MS) {
          last->size--; // 末尾(最後に押したキー)を外し、独立要素として追加
          NGList e;
          initializeList(&e);
          addToList(&e, last_pressed_kc);
          addToListArray(&nginput, &e);
          defer_flush = false;
          // 分割により手前の要素はこれ以上結合されないので確定出力する
          while (nginput.size > 1) {
            ng_type(&(nginput.elements[0]));
            removeFromListArrayAt(&nginput, 0);
          }
        }
      }

      pressed_keys &= ~ng_key[keycode - NG_Q]; // キーの重ね合わせ

      if (pressed_keys == 0UL) {
        while (nginput.size > 0) {
          ng_type(&(nginput.elements[0]));
          removeFromListArrayAt(&nginput, 0);
        }
        defer_flush = false;
      } else {
        if (nginput.size > 0 &&
            (!defer_flush || includeList(&(nginput.elements[0]), keycode) >= 0) &&
            number_of_candidates(&(nginput.elements[0])) == 1) {
          ng_type(&(nginput.elements[0]));
          removeFromListArrayAt(&nginput, 0);
          defer_flush = false;
        }
      }

      #if defined(CONSOLE_ENABLE)
          uprintf("<process_naginata released=%u nginput.size=%u\n", keycode, nginput.size);
      #endif
    }
    return false;
  }

  return true;
}

// 保留中の確定出力を、重なり閾値の経過後に行う(キーイベント外のタイマー処理)
void naginata_task(void) {
  if (defer_flush && timer_elapsed(last_press_time) >= NG_MIN_OVERLAP_MS) {
    defer_flush = false;
    if (nginput.size > 0 && number_of_candidates(&(nginput.elements[0])) == 1) {
      ng_type(&(nginput.elements[0]));
      removeFromListArrayAt(&nginput, 0);
    }
  }
}

__attribute__((weak)) void housekeeping_task_user(void) {
  naginata_task();
}

// キー入力を文字に変換して出力する
static void ng_type(NGList *keys) {
  #if defined(CONSOLE_ENABLE)
    uprintf(">ng_type size=%u\n", keys->size);
  #endif
  if (keys->size == 0) return;

  naginata_kanamap bngdickana;

  if (keys->size == 1 && keys->elements[0] == NG_SHFT2) {
    tap_code16(KC_ENT);
    return;
  }

  bool ftype = false;
  uint32_t keyset = 0UL;
  for (int i = 0; i < keys->size; i++) {
    keyset |= ng_key[keys->elements[i] - NG_Q];
  }
  for (int i = 0; i < sizeof ngdickana / sizeof bngdickana; i++) {
    memcpy_P(&bngdickana, &ngdickana[i], sizeof(bngdickana));
    if ((bngdickana.shift | bngdickana.douji) == keyset) {
      if (bngdickana.kana[0] > 0) {
        send_string(bngdickana.kana);
      } else {
        bngdickana.func();
      }
      ftype = true;
      break;
    }
  }
  // JIみたいにJIを含む同時押しはたくさんあるが、JIのみの同時押しがないとき
  // 最後の１キーを別に分けて変換する
  if (!ftype) {
    // 修正: 1キーで一致しない場合はこれ以上分割できないので打ち切る。
    if (keys->size <= 1) return;
    NGList a, b;
    initializeList(&a);
    initializeList(&b);
    for (int i = 0; i < keys->size - 1; i++) {
      addToList(&a, keys->elements[i]);
    }
    addToList(&b, keys->elements[keys->size - 1]);
    ng_type(&a);
    ng_type(&b);
  }

  #if defined(CONSOLE_ENABLE)
    uprintf("<ng_type\n");
  #endif
}

// Helper function for counting matches/candidates
static int count_kana_entries(NGList *keys, bool exact_match) {
  if (keys->size == 0 || keys->size > 3) return 0;

  naginata_kanamap bngdickana;
  int count = 0;
  uint32_t keyset0 = 0UL, keyset1 = 0UL, keyset2 = 0UL;

  // keysetを配列にしたらバイナリサイズが増えた
  switch (keys->size) {
    case 1:
      keyset0 = ng_key[keys->elements[0] - NG_Q];
      break;
    case 2:
      keyset0 = ng_key[keys->elements[0] - NG_Q];
      keyset1 = ng_key[keys->elements[1] - NG_Q];
      break;
    default:
      keyset0 = ng_key[keys->elements[0] - NG_Q];
      keyset1 = ng_key[keys->elements[1] - NG_Q];
      keyset2 = ng_key[keys->elements[2] - NG_Q];
      break;
  }

  for (int i = 0; i < sizeof ngdickana / sizeof bngdickana; i++) {
    memcpy_P(&bngdickana, &ngdickana[i], sizeof(bngdickana));
    bool matches = false;

    switch (keys->size) {
      case 1:
        if (exact_match) {
          matches = (bngdickana.shift == keyset0) ||
                   (bngdickana.shift == 0UL && bngdickana.douji == keyset0);
        } else {
          matches = ((bngdickana.shift & keyset0) == keyset0) ||
                   (bngdickana.shift == 0UL && (bngdickana.douji & keyset0) == keyset0);
        }
        break;
      case 2:
        if (exact_match) {
          matches = (bngdickana.shift == (keyset0 | keyset1)) ||
                   (bngdickana.shift == keyset0 && bngdickana.douji == keyset1) ||
                   (bngdickana.shift == 0UL && bngdickana.douji == (keyset0 | keyset1));
        } else {
          matches = (bngdickana.shift == (keyset0 | keyset1)) ||
                   (bngdickana.shift == keyset0 && (bngdickana.douji & keyset1) == keyset1) ||
                   (bngdickana.shift == 0UL && (bngdickana.douji & (keyset0 | keyset1)) == (keyset0 | keyset1));
          // しぇ、ちぇ、など2キーで確定してはいけない
          if (matches && (bngdickana.shift | bngdickana.douji) != (keyset0 | keyset1)) {
            count = 2;
          }
        }
        break;
      default:
        if (exact_match) {
          matches = (bngdickana.shift == (keyset0 | keyset1) && bngdickana.douji == keyset2) ||
                   (bngdickana.shift == keyset0 && bngdickana.douji == (keyset1 | keyset2)) ||
                   (bngdickana.shift == 0UL && bngdickana.douji == (keyset0 | keyset1 | keyset2));
        } else {
          matches = (bngdickana.shift == (keyset0 | keyset1) && (bngdickana.douji & keyset2) == keyset2) ||
                   (bngdickana.shift == keyset0 && (bngdickana.douji & (keyset1 | keyset2)) == (keyset1 | keyset2)) ||
                   (bngdickana.shift == 0UL && (bngdickana.douji & (keyset0 | keyset1 | keyset2)) == (keyset0 | keyset1 | keyset2));
        }
        break;
    }

    if (matches) {
      count++;
      if (count > 1) break;
    }
  }

  return count;
}

static int number_of_matches(NGList *keys) {
  #if defined(CONSOLE_ENABLE)
    uprintf(">number_of_matches\n");
  #endif

  int result = count_kana_entries(keys, true);

  #if defined(CONSOLE_ENABLE)
    uprintf("<number_of_matches nom=%u\n", result);
  #endif
  return result;
}

static int number_of_candidates(NGList *keys) {
  #if defined(CONSOLE_ENABLE)
    uprintf(">number_of_candidates\n");
  #endif

  int result = count_kana_entries(keys, false);

  #if defined(CONSOLE_ENABLE)
    uprintf("<number_of_candidates noc=%u\n", result);
  #endif
  return result;
}

static void nofunc(void) {}

static void ng_T(void) {
  ng_left(1);
}

static void ng_Y(void) {
  ng_right(1);
}

static void ng_ST(void) {
  register_code(KC_LSFT);
  ng_left(1);
  unregister_code(KC_LSFT);
}

static void ng_SY(void) {
  register_code(KC_LSFT);
  ng_right(1);
  unregister_code(KC_LSFT);
}

static void ngh_DFY(void) {
  ng_home();
}

static void ngh_DFU(void) {
  register_code(KC_LSFT);
  ng_end();
  unregister_code(KC_LSFT);
  tap_code(KC_BSPC);
}

static void ngh_DFI(void) {
  ng_saihenkan();
}

static void ngh_DFP(void) {
  register_code(KC_LSFT);
  tap_code(KC_ESC);
  tap_code(KC_ESC);
  tap_code(KC_ESC);
  unregister_code(KC_LSFT);
}

static void ngh_DFH(void) {
  tap_code(KC_ENT);
  ng_end();
}

static void ngh_DFJ(void) {
  ng_up(1);
}

static void ngh_DFK(void) {
  register_code(KC_LSFT);
  ng_up(1);
  unregister_code(KC_LSFT);
}

static void ngh_DFL(void) {
  register_code(KC_LSFT);
  ng_up(7);
  unregister_code(KC_LSFT);
}

static void ngh_DFSCLN(void) {
  ng_katakana();
}

static void ngh_DFN(void) {
  ng_end();
}

static void ngh_DFM(void) {
  ng_down(1);
}

static void ngh_DFCOMM(void) {
  register_code(KC_LSFT);
  ng_down(1);
  unregister_code(KC_LSFT);
}

static void ngh_DFDOT(void) {
  register_code(KC_LSFT);
  ng_down(7);
  unregister_code(KC_LSFT);
}

static void ngh_DFSLSH(void) {
  ng_hiragana();
}

static void ngh_JKQ(void) {
  ng_eof();
}

static void ngh_JKW(void) {
  ng_send_unicode_string_P(PSTR("／"));
}

static void ngh_JKR(void) {
  ng_save();
}

static void ngh_JKT(void) {
  tap_code(KC_SLASH);
}

static void ngh_JKA(void) {
  ng_send_unicode_string_P(PSTR("……"));
}

static void ngh_JKS(void) {
  ng_send_unicode_string_P(PSTR("『"));
}

static void ngh_JKD(void) {
  ng_send_unicode_string_P(PSTR("？"));
}

static void ngh_JKF(void) {
  ng_send_unicode_string_P(PSTR("「"));
}

static void ngh_JKG(void) {
  ng_send_unicode_string_P(PSTR("（"));
}

static void ngh_JKZ(void) {
  ng_send_unicode_string_P(PSTR("――"));
}

static void ngh_JKX(void) {
  ng_send_unicode_string_P(PSTR("』"));
}

static void ngh_JKC(void) {
  ng_send_unicode_string_P(PSTR("！"));
}

static void ngh_JKV(void) {
  ng_send_unicode_string_P(PSTR("」"));
}

static void ngh_JKB(void) {
  ng_send_unicode_string_P(PSTR("）"));
}

static void ngh_CVY(void) {
  register_code(KC_LSFT);
  ng_home();
  unregister_code(KC_LSFT);
}

static void ngh_CVU(void) {
  ng_cut();
}

static void ngh_CVI(void) {
  ng_saihenkan();
}

static void ngh_CVO(void) {
  ng_paste();
}

static void ngh_CVP(void) {
  ng_undo();
}

static void ngh_CVH(void) {
  ng_copy();
}

static void ngh_CVJ(void) {
  ng_left(1);
}

static void ngh_CVK(void) {
  ng_right(1);
}

static void ngh_CVL(void) {
  register_code(KC_LSFT);
  ng_left(7);
  unregister_code(KC_LSFT);
}

static void ngh_CVSCLN(void) {
  register_code(KC_LSFT);
  ng_right(7);
  unregister_code(KC_LSFT);
}

static void ngh_CVN(void) {
  register_code(KC_LSFT);
  ng_end();
  unregister_code(KC_LSFT);
}

static void ngh_CVM(void) {
  register_code(KC_LSFT);
  ng_left(1);
  unregister_code(KC_LSFT);
}

static void ngh_CVCOMM(void) {
  register_code(KC_LSFT);
  ng_right(1);
  unregister_code(KC_LSFT);
}

static void ngh_CVDOT(void) {
  ng_end();
  register_code(KC_LSFT);
  ng_home();
  unregister_code(KC_LSFT);
}

static void ngh_CVSLSH(void) {
  ng_redo();
}

static void ngh_MCQ(void) {
  ng_send_unicode_string_P(PSTR("｜"));
}

static void ngh_MCW(void) {
  ng_send_unicode_string_P(PSTR("　　　×　　　×　　　×"));
  tap_code(KC_ENT);
}

static void ngh_MCE(void) {
  ng_home();
  ng_right(1);
  ng_end();
  tap_code(KC_DEL);
  tap_code(KC_DEL);
  ng_left(1);
}

static void ngh_MCR(void) {
  ng_home();
  tap_code(KC_ENT);
  tap_code(KC_SPC);
  ng_left(1);
}

static void ngh_MCT(void) {
  ng_send_unicode_string_P(PSTR("○"));
}

static void ngh_MCA(void) {
  ng_send_unicode_string_P(PSTR("《"));
}

static void ngh_MCS(void) {
  ng_send_unicode_string_P(PSTR("【"));
}

static void ngh_MCD(void) {
  ng_home();
  ng_right(1);
  ng_end();
  tap_code(KC_DEL);
  tap_code(KC_DEL);
  tap_code(KC_DEL);
  tap_code(KC_DEL);
  ng_left(1);
}

static void ngh_MCF(void) {
  ng_home();
  tap_code(KC_ENT);
  tap_code(KC_SPC);
  tap_code(KC_SPC);
  tap_code(KC_SPC);
  ng_left(1);
}

static void ngh_MCG(void) {
  tap_code(KC_SPC);
  tap_code(KC_SPC);
  tap_code(KC_SPC);
}

static void ngh_MCZ(void) {
  ng_send_unicode_string_P(PSTR("》"));
}

static void ngh_MCX(void) {
  ng_send_unicode_string_P(PSTR("】"));
}

static void ngh_MCC(void) {
  ng_send_unicode_string_P(PSTR("」"));
  tap_code(KC_ENT);
}

static void ngh_MCV(void) {
  ng_send_unicode_string_P(PSTR("」"));
  tap_code(KC_ENT);
  ng_send_unicode_string_P(PSTR("「"));
}

static void ngh_MCB(void) {
  ng_send_unicode_string_P(PSTR("」"));
  tap_code(KC_ENT);
  tap_code(KC_SPC);
}

static void ng_cut(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_X));
      break;
    case NG_MAC:
      tap_code16(LCMD(KC_X));
      break;
  }
}

static void ng_copy(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_C));
      break;
    case NG_MAC:
      tap_code16(LCMD(KC_C));
      break;
  }
}

static void ng_paste(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_V));
      break;
    case NG_MAC:
      register_code(KC_LCMD);
      wait_ms(100);
      tap_code(KC_V);
      wait_ms(100);
      unregister_code(KC_LCMD);
      wait_ms(100);
      break;
  }
}


static void ng_up(uint8_t c) {
  for (uint8_t i = 0; i < c; i++) {
    tap_code(KC_UP);
  }
}

static void ng_down(uint8_t c) {
  for (uint8_t i = 0; i < c; i++) {
    tap_code(KC_DOWN);
  }
}

static void ng_left(uint8_t c) {
  for (uint8_t i = 0; i < c; i++) {
    tap_code(KC_LEFT);
  }
}

static void ng_right(uint8_t c) {
  for (uint8_t i = 0; i < c; i++) {
    tap_code(KC_RIGHT);
  }
}

static __attribute__((unused)) void ng_prev_char(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      if (naginata_config.tategaki) {
        ng_up(1);
      } else {
        ng_left(1);
      }
      return;
    case NG_MAC:
      tap_code16(LCTL(KC_B));
      return;
    }
}

static __attribute__((unused)) void ng_next_char(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      if (naginata_config.tategaki) {
        ng_down(1);
      } else {
        ng_right(1);
      }
      return;
    case NG_MAC:
      tap_code16(LCTL(KC_F));
      return;
    }
}

static __attribute__((unused)) void ng_next_row(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      if (naginata_config.tategaki) {
        ng_left(1);
      } else {
        ng_down(1);
      }
      return;
    case NG_MAC:
      tap_code16(LCTL(KC_N));
      return;
    }
}

static __attribute__((unused)) void ng_prev_row(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      if (naginata_config.tategaki) {
        ng_right(1);
      } else {
        ng_up(1);
      }
      return;
    case NG_MAC:
      tap_code16(LCTL(KC_P));
      return;
    }
}

static void ng_home(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code(KC_HOME);
      break;
    case NG_MAC:
      tap_code16(LCTL(KC_A));
      break;
  }
}

static void ng_end(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code(KC_END);
      break;
    case NG_MAC:
      tap_code16(LCTL(KC_E));
      break;
  }
}

static void ng_katakana(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_I));
      break;
    case NG_MAC:
      tap_code16(LCTL(KC_K));
      break;
  }
}

static void ng_save(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_S));
      break;
    case NG_MAC:
      tap_code16(LCMD(KC_S));
      break;
  }
}

static void ng_hiragana(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_U));
      break;
    case NG_MAC:
      tap_code16(LCTL(KC_J));
      break;
  }
}

static void ng_redo(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_Y));
      break;
    case NG_MAC:
      tap_code16(LSFT(LCMD(KC_Z)));
      break;
  }
}

static void ng_undo(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_Z));
      break;
    case NG_MAC:
      tap_code16(LCMD(KC_Z));
      break;
  }
}

static void ng_saihenkan(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code(KC_INT4);
      break;
    case NG_MAC:
      tap_code(KC_LANGUAGE_1);
      tap_code(KC_LANGUAGE_1);
      break;
  }
}

static void ng_eof(void) {
  switch (naginata_config.os) {
    case NG_WIN:
    case NG_LINUX:
      tap_code16(LCTL(KC_END));
      break;
    case NG_MAC:
      tap_code16(LCMD(KC_DOWN));
      break;
  }
}
