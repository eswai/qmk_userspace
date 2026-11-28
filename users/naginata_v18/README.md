# QMK薙刀式 v18トップ版

薙刀式v18のQMK実装です。

【薙刀式】v18トップ版、発表。
https://oookaworks.seesaa.net/article/521080503.html

## Unicodeによる記号入力

編集モードの記号入力には、WindowsではWinCompose、macOSではIshizukiを利用します。
macOSは`naginata_v18_ok`と同じ方式でUnicode入力を送ります。
Karabiner-ElementsによるUnicode Hex Inputへの切り替え設定は不要です。

https://github.com/eswai/Ishizuki

## macOSのかな/英数と連動する(raw HID)

Ishizukiとraw HIDで通信し、macOSのかな/英数に薙刀式のオンオフを合わせます。
マウスやトラックパッド、他のアプリ、`⌘Space`、あるいはキーボード以外の手段で
かな/英数が切り替わっても、薙刀式のオンオフがずれません。

通信は **mac → キーボードの一方向** です。キーボードはmacの状態に従うだけで、
受け取った状態に対してかな/英数キーを送り返さないので、往復して振動することはありません。
逆向き(キーボード → mac)は従来どおり、`naginata_on`/`naginata_off`が送る
かな(`KC_LANG1`)/英数(`KC_LANG2`)キーで切り替わるので、HIDで送るものはありません。

### ビルド時の有効化 / 無効化

使うには、キーマップの`rules.mk`で有効にします(容量が厳しいAVRのために既定はオフ)。

```make
RAW_ENABLE = yes
```

ホスト側はIshizukiのメニューに接続台数が出ます。
`RAW_USAGE_PAGE`/`RAW_USAGE_ID`はQMKの既定値(`0xFF60`/`0x61`)を使います。

### 実行時のオン / オフ

`RAW_ENABLE = yes`でビルドした状態でも、キーコード`NG_HIDS`(または`naginata_hid_sync_toggle()` / `naginata_set_hid_sync(bool)`)で連動のオン/オフを切り替えられます。設定はEEPROMに保存され、`NG_SHOS`の出力にも`/hid`または`/nohid`として表示されます(既定はオン)。

### プロトコル

32バイト固定長。余りは0埋め。

| バイト | 内容 |
| --- | --- |
| 0 | マジック `'N'` |
| 1 | コマンド `STATE` (0x01) |
| 2 | 1:かな(薙刀式オン) / 0:英数(オフ) |

Ishizukiは入力ソースが変わったときと、キーボードを見つけたときに送ります。
後者があるので、Ishizukiとキーボードのどちらを先に起動しても、
またキーボードを挿し直しても同期します。

## オーバーラップ処理(短い重なりの個別打鍵判定)

キープレスが少しでも重なると同時押しと判定するのではなく、重なり時間が閾値
`NG_MIN_OVERLAP_MS`未満なら、同時押しではなく個別の打鍵として
扱います。高速なロールオーバー打鍵(例: F→U をわずかに重ねて打つ)が
「ざ」に誤爆せず「か」+「BS」になります。
0に設定すると、従来通りの同時押し判定になります。
