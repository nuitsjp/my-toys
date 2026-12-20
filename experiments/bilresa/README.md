# BILRESA スクロールホイールの実機検証

Windows の OpenThread ホストと Matter コントローラーでリモコンを1台接続し、回転、押下、最後に操作したグループを WPF に表示します。調整値は 0〜100 で、Windows の音量は変更しません。MyToys 本体とは別にビルドします。

## ビルド

Windows x64、PowerShell 7、.NET 10 SDK、Node.js 24、CMake 4、Ninja、LLVM-MinGW UCRT x64 を使用します。LLVM-MinGW の `bin` は実行時にも PATH に含めてください。

[ESP-IDF](https://github.com/espressif/esp-idf/tree/fb093e5867370251c1285714abc537663ca48133) の `fb093e5867370251c1285714abc537663ca48133` をサブモジュール込みで用意し、`IDF_PATH` にそのルートを指定します。OpenThread と mbedTLS もそこからビルドします。以下の作業ディレクトリは `experiments/bilresa` です。

```powershell
cmake -S netprobe -B netprobe/out -G Ninja `
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ `
  -DOT_PLATFORM=external "-DOT_PLATFORM_CONFIG=$((Resolve-Path netprobe/platform.h).Path.Replace('\','/'))" `
  -DBUILD_TESTING=OFF -DOT_APP_CLI=OFF -DOT_APP_NCP=OFF -DOT_APP_RCP=OFF -DOT_MTD=OFF -DOT_RCP=OFF `
  -DOT_COMPILE_WARNING_AS_ERROR=OFF -DOT_DIAGNOSTIC=OFF -DOT_PING_SENDER=OFF -DOT_TCP=OFF `
  -DOT_SERVICE=ON -DOT_SRP_CLIENT=ON -DOT_SRP_SERVER=ON -DOT_BORDER_ROUTER=ON `
  -DOT_DNSSD_SERVER=ON -DOT_ECDSA=ON -DOT_LOG_LEVEL=INFO
cmake --build netprobe/out --target host pair monitor listen
npm ci --prefix controller
dotnet build Bilresa -c Release
```

## 登録済みのリモコンを使う

NanoC6 を COM8 に接続します。RCP は上記 ESP-IDF の `examples/openthread/ot_rcp`、ESP32-C6、USB Serial/JTAG、フラッシュ 4 MB の構成です。COM8 を開くアプリは同時に1つだけ起動してください。

`MYTOYS_THREAD_STATE` に、登録した Windows ユーザーの `thread.dpapi` と `controller` ディレクトリがあるフォルダーの絶対パスを設定します。既存環境では `%LOCALAPPDATA%\MyToys` 内の該当フォルダーを指定します。

```powershell
$env:MYTOYS_THREAD_STATE = Read-Host '登録情報のフォルダーの絶対パス'
.\Bilresa\bin\Release\net10.0-windows\Bilresa.exe
```

受信中にホイールを回すと数値が更新され、スライダーが追従します。ボディでグループを変更した場合、次のホイール操作で表示が変わります。起動と操作の記録は `%LOCALAPPDATA%\MyToys\Bilresa` 内の `startup.jsonl` と `operations.jsonl` に追記します。

## 新しく登録する場合のみ

Bluetooth LE を有効にし、登録情報はリポジトリの外に保存します。以下は空のフォルダーで Thread ネットワークを作成する例です。`host.exe` の終了後に BILRESA をペアリングモードにし、QR コードから読み取った `MT:` で始まる文字列をマスク入力します。`pair.exe` は Thread の認証情報を親プロセスに渡すため、必ず `pair.mjs` から起動してください。

```powershell
$env:MYTOYS_THREAD_STATE = Join-Path $env:LOCALAPPDATA 'MyToys/BilresaThread'
New-Item -ItemType Directory -Path $env:MYTOYS_THREAD_STATE -ErrorAction Stop
Start-Process -FilePath (Resolve-Path netprobe/out/host.exe) -WorkingDirectory $env:MYTOYS_THREAD_STATE -NoNewWindow -Wait
Push-Location controller
try {
    Read-Host 'Matter QR' -MaskInput | node pair.mjs
} finally {
    Pop-Location
}
```

`COMMISSIONED` が表示されたら、同じ PowerShell から WPF アプリを起動します。セットアップコードや登録情報を Git やログに残さないでください。
