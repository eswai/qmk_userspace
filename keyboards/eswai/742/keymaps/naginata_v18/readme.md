# 薙刀式カナ配列キーマップ

薙刀式カナ配列による入力をQMKで実現します。薙刀式v17に準拠しています。
編集モードも実装していますが、
編集モードでの記号入力方式がOSによって異なるので、
使用するOS(Windows、MacOS、Linux)によって切り替える必要があります。
切り替えは再コンパイル不要で、動的に切り替えられます。

## OSの設定

1. OSのキーボード設定を日本語106キーボードにする。
2. Windowsの場合は[WinCompose](http://wincompose.info/)をインストールする。
3. MacOSの場合は、ユーザー辞書にnaginata_dictionary.plistを登録する。

## QMKファームウェアの設定

独自拡張として、標準のシフト&スペースに加えて、シフト&エンターキーを追加しました。
NG_SHFT2をキーマップに配置すると、単押しならエンター、
同時押しで薙刀式のシフトキーとして機能します。

OLEDが有効な場合には左側のOLEDには、
日本語入力モードに応じて「かな」または「ABC」と表紙されます。
右側のOLEDには薙刀式のロゴが表示されます。薙刀式のロゴは大岡俊彦氏に帰属します。

## キーボードの切り替え操作

以下の機能を動的に切り替えることができます。
設定内容はEEPROMに記録されるので、
キーボードを取り外しても設定は保存されています。

| 設定項目 | 設定 | キーコード | 関数呼び出し | 
|---|---|---|---|
| OS切り替え            | Windows  | NGSW_WIN  | switchOS(NG_WIN)  | 
|                       | MacOS    | NGSW_MAC  | switchOS(NG_MAC)  | 
|                       | Linux    | NGSW_LNX  | switchOS(NG_LNX)  | 
| raw HID連動           | ON/OFFトグル   | NG_HIDS   | naginata_hid_sync_toggle() | 
| 現在設定の出力        |   | NG_SHOS   | ng_show_os()  | 

OLEDをオンにしているときは、設定の状態がOLEDに表示されます。
 * 1行目 OS設定。Windows、Mac、Linuxの頭文字です。
