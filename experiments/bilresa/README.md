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

### 調整値を変える

- 通常は回し始めの 1 目盛りをすぐ反映します。以降は約 0.5 秒ごとの増加分が 1〜5 目盛りなら 1 倍、6〜9 目盛りなら 2 倍、10 目盛り以上なら 3 倍で調整値を変えます。たとえば 7 目盛りの増加で調整値は 14 変わります。
- リモコンの累積回数が上限の 18 に達した通知では、増加分が小さくても直前の倍率を下げません。次の操作や逆方向への切り返しは 1 倍から始まります。ホイールの状態欄には直近の倍率を表示します。
- 数値とスライダーは同時に更新します。連続回転の開始通知が繰り返し届くと、回数が届くまで 1 目盛り先を「予測」として表示します。予測は確定値に加算しません。
- 狙った値に近づいたら「微調整（1 ずつ）」をオンにします。次の回転開始通知から、まとめて届く回転量にかかわらず 1 ずつ変わります。連続回転中は約 0.5 秒に 1 回です。設定を切り替えても受信済みの分は再計算しません。
- 切り返した後に旧方向の回数や完了通知が届いても、調整値と操作表示は変わりません。「最近の操作」の回数はリモコンから届いた累積回数です。

### 受信するグループを選ぶ

「受信対象」は起動時に「すべて」です。受信中に 1・2・3 のいずれかを選ぶと、そのグループの時計回り・反時計回り・押下だけを購読します。切替中は操作を受け付けません。「受信中」に戻ってから操作してください。再接続時は選択を維持します。

接続や受信対象の切替後は、ホイールを操作するまで「最後に操作したグループ」の番号は「—」になり、画面の LED は消灯します。ボディだけを押しても切替通知は届きません。受信対象の指定は Windows 側の設定です。本体で選択中のグループはリモコンの LED で確認してください。

起動と購読切替は `%LOCALAPPDATA%\MyToys\Bilresa\startup.jsonl`、操作は同じフォルダーの `operations.jsonl` に追記します。回転では受信した累積回数（`count`）、倍率を掛ける前の目盛り数（`increment`）、倍率（`multiplier`）、微調整の有無（`fineStep`）、確定値（`before`・`after`）、予測値（`preview`）を記録します。無視した通知は `ignored: true` で識別できます。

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
