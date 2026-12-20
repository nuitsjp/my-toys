# my-toys

Windows 向けの WPF アプリです。起動すると空のメインウィンドウが開きます。

[BILRESA と NanoC6 の実機検証アプリ](experiments/bilresa/README.md)は独立して起動できます。

Windows に .NET Framework 4.8.1 Developer Pack と mise を用意し、リポジトリのルートで実行します。

```powershell
$env:MISE_ACTIVATE_AGGRESSIVE = '1'
mise trust
mise run setup
mise run dev
```

先頭の設定は、この PowerShell セッションで mise が管理する .NET と Node.js を優先し、システムにインストール済みの別バージョンとの混在を防ぎます。

Visual Studio では [MyToys.slnx](MyToys.slnx) を開き、[MyToys](app/MyToys.csproj) をスタートアッププロジェクトに指定します。

検証は `mise run verify` で実行します。[実行手順](docs/project.md#commands)、[参照アプリ](reference/README.md)、[Matter リモコンの調査記録](docs/my-toys-thread-handoff.md)も参照してください。
