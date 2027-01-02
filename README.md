# my-toys

Windows 向けの WPF アプリです。起動するとタスクトレイに常駐します。終了はアイコンの右クリックから選びます。

BILRESA を使う場合は、下記の実機検証手順で NanoC6 を登録してください。本体のビルド時に通信プログラム `monitor.exe` を自動でビルドし、同梱します。テスターとは同じ COM ポートを同時に使えません。既定は COM8 で、環境変数 MYTOYS_NANOC6_PORT で変更できます。

- メニューを閉じているときは、回転で音量を 1 ポイントずつ調整し、長押しで既定の出力機器のミュートを切り替えます。ミュート中に回すと、最初の 1 ステップから音量が変わり、ミュートが解除されます。レイヤーごとの割り当てはありません。
- 短押しでメインディスプレイの右上にメニューを開き、回転で選択、短押しで決定します。「サウンド出力」ではもう一度回して機器を選び、短押しで Windows の既定の出力を変更します。通話用の設定は変更しません。
- 出力機器の選択中に長押しすると、変更せずに「サウンド出力」に戻ります。メインメニューで長押しすると閉じます。
- ほかのツールは仮表示です。12 秒間操作しないと閉じます。トレイアイコンの左クリックでも開けます。画面上ではホイールで選択、左クリックで決定、右クリックでキャンセルできます。

[BILRESA と NanoC6 の実機検証アプリ](samples/bilresa/README.md)は独立して起動できます。

Windows に .NET Framework 4.8.1 Developer Pack、mise、LLVM-MinGW UCRT x64 を用意します。LLVM-MinGW の `bin` はビルド時と実行時の PATH に含めてください。新しいワークスペースではリポジトリのルートで次の初期化を行います。CMake と Ninja は mise が導入します。

```powershell
$env:MISE_ACTIVATE_AGGRESSIVE = '1'
mise trust
mise run setup
```

先頭の設定は、この PowerShell セッションで mise が管理する .NET と Node.js を優先し、システムにインストール済みの別バージョンとの混在を防ぎます。

初期化後は `mise run dev` で起動します。Visual Studio では [MyToys.slnx](MyToys.slnx) を開き、[MyToys](app/MyToys.csproj) をスタートアッププロジェクトに指定します。

検証は `mise run verify` で実行します。[実行手順](docs/project.md#commands)、[参照アプリ](reference/README.md)、[Matter リモコンの調査記録](docs/my-toys-thread-handoff.md)も参照してください。
