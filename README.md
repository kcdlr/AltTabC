# AltTabC

Windows の Alt + Tab で、ウィンドウの候補をドラッグして並べ替えられる常駐アプリです。よく行き来するウィンドウを隣に置くと、次からは短いキー操作で切り替えられます。

対応環境は Windows 10 22H2 / Windows 11（x64）です。

## 使い方

1. AltTabC を起動し、Alt を押したまま Tab を押します。
2. Alt を押したまま、移動したいタイルを別のタイルまでドラッグします。
3. Tab や矢印キーでウィンドウを選び、Alt を離して切り替えます。Esc で選択を取り消せます。

並べ替えた順序は次の切り替えにも反映されます。前面に出したウィンドウは先頭に移ることがあります。通常の再起動で並び順はリセットされます。

タイルを右クリックすると、表示名の変更、最前面表示、トレイへの格納、アプリごとの音量調整などができます。一時停止と終了は通知領域のアイコンから操作します。[詳しい操作方法](docs/user-guide.md)

## どちらの版を使うか

| 配布形式 | 起動方法 | 向いている使い方 |
| --- | --- | --- |
| ポータブル版 | ZIP を展開して `AltTabC.exe` を実行 | インストールせずに試す |
| インストール版 | ZIP 内のセットアップを実行し、スタートメニューから起動 | サインイン時に管理者として自動起動する |

どちらも同じ実行ファイルを使います。通常権限で管理者権限のアプリに切り替えると、操作が一時的に止まることがあります。どちらの版でも通知領域から「管理者として再起動」を選べます。自動起動の条件は[管理者としての起動](docs/user-guide.md#管理者としての起動)をご覧ください。

### BOOTH 用の配布ファイル（v0.1.25）

[v0.1.25 のソースコード](https://github.com/kcdlr/AltTabC/tree/v0.1.25) から、BOOTH 用の ZIP を作成しました。

この版の実行ファイルは未署名です。Windows が警告を表示したり、実行を制限したりする場合があります。ダウンロードした ZIP の SHA-256 は PowerShell の `Get-FileHash -LiteralPath 'ファイルのパス'` で確認できます。

| ZIP | SHA-256 |
| --- | --- |
| ポータブル版 | `81f16591f8a606d91b77ace093a1c82fa1d4b0a6f5cdb6d0243058bef5ef7951` |
| インストール版 | `bb264eba294b14e15c43373359d3d361d76cb41edf80db9e25ad982ddc8077e6` |

## ソースからビルドする

Visual Studio 2022 または Build Tools で「C++ によるデスクトップ開発」を選び、MSVC v143 と Windows SDK 10.0.22000 以降を用意します。リポジトリのルートで PowerShell を開きます。

```powershell
.\build.ps1
```

Debug と Release の両方をビルドし、それぞれの自動テストを実行します。起動するファイルは `artifacts\Release\AltTabC.exe` です。テストだけを再実行するには `.\test.ps1` を使います。

配布用 ZIP とセットアップ EXE を作る場合は、Inno Setup 7.1.1 以降も必要です。以下は v0.1.25 のソースから配布ファイルを作る例です。別の版を作るときはバージョン番号を変更してください。

```powershell
.\package.ps1 -Version 0.1.25
```

出力先は `dist\0.1.25\` です。既存の出力や作業用の `artifacts\package-0.1.25\` があると処理が停止します。上のハッシュ値は配布用に作成した ZIP 固有の値です。

## 実装とテスト

AltTabC は C++20 と Win32 で実装しています。キーボードとマウスの入力処理は [InputHook.cpp](src/InputHook.cpp)、候補の並び順は [RuntimeOrder.cpp](src/RuntimeOrder.cpp)、前面への切り替えは [ForegroundActivation.cpp](src/ForegroundActivation.cpp) で確認できます。

- [設計とスレッド構成](docs/architecture.md)
- [起動・インストール・リリースの検証](docs/validation.md)
- [デスクトップでの操作テスト](docs/manual-test.md)

AltTabC のコードと文書の作成には生成 AI を使用しています。

## ライセンス

AltTabC は [MIT ライセンス](LICENSE) で提供しています。Microsoft PowerToys から取り込んだ [AltWindowCycleLogic.h](third_party/powertoys/AltWindowCycleLogic.h) の出典とライセンスは、[第三者ライセンスの通知](THIRD-PARTY-NOTICES.md) と [Microsoft のライセンス全文](third_party/powertoys/LICENSE) に記載しています。
