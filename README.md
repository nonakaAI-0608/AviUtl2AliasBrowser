# AviUtl2AliasBrowser

AviUtl ExEdit2（AviUtl2）用の汎用プラグイン「エイリアスブラウザ」です。
エイリアスフォルダ（`C:\ProgramData\aviutl2\Alias`）の `.object` / `.effect` をツリー表示し、検索して、そのまま使えます。

## できること
- フォルダごとに折りたためる、罫線つきのツリー表示（フォルダ → `.object` → `.effect` の順）
- 色分け：`.object` は青、`.effect` はオレンジ
- 検索：スペース区切りで AND 検索。大文字/小文字・全角/半角・ひらがな/カタカナを区別しません
- 中身検索：「エイリアスに含まれるフィルタも検索する」にチェック（初期値 ON）で、含まれるフィルタ名・スクリプト名・設定値も検索
- `.effect` をダブルクリック → タイムラインで選択中のオブジェクトにエフェクトを追加
- `.effect` を設定ダイアログ（オブジェクト設定）へドラッグ → 表示中のオブジェクトにエフェクトを追加
- `.object` をダブルクリック → 現在位置に配置／タイムラインへドラッグ → 好きな位置に配置
- 単一オブジェクトの `.object` を設定ダイアログへドラッグ → 含まれるフィルタ効果だけを表示中のオブジェクトに追加
- Alias フォルダの変更を自動で反映

## 必要なもの
- Windows 10 / 11（64bit）
- AviUtl ExEdit2 version 2.1.21 以降

## インストール
1. [リリース](https://github.com/nonakaAI-0608/AviUtl2AliasBrowser/releases/latest) から `AviUtl2AliasBrowser_vX.Y.Z.au2pkg.zip` をダウンロードします。
2. 起動中の AviUtl2 のプレビュー画面に、そのままドラッグ＆ドロップしてインストールし、AviUtl2 を再起動します。
3. メニューバーの「表示」から「エイリアスブラウザ」を表示します。

手動で入れる場合は、`AviUtl2AliasBrowser_vX.Y.Z.zip` の中の `AliasBrowser.aux2` を `C:\ProgramData\aviutl2\Plugin\` にコピーしてください。

使い方の詳細は [README.txt](README.txt) を参照してください。

## ビルド
Visual Studio 2022（「C++ によるデスクトップ開発」）で `build.bat` を実行すると `build\AliasBrowser.aux2` ができます。

## ライセンス
MIT License（[LICENSE](LICENSE)）
本プラグインは AviUtl ExEdit2 Plugin SDK（© ＫＥＮくん、MIT License、[sdk/LICENSE_aviutl2_sdk.txt](sdk/LICENSE_aviutl2_sdk.txt)）のヘッダーを含みます。
