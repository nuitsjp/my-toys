# BILRESA スクロールホイールの実機検証

NanoC6 が BILRESA 1 台の Thread 親機と Matter コントローラーを兼ねます。OpenThread が無線通信とサービス登録（SRP）を管理し、[rs-matter](https://github.com/project-chip/rs-matter) が認証済みのセッション（CASE）を確立して Switch クラスターのイベントを購読します。Windows では `monitor.exe` が USB シリアル経由で状態と操作を受け取り、WPF に回転、押下、最後に操作したグループを表示します。調整値は 0〜100 で、Windows の音量は変更しません。MyToys 本体とは別にビルドします。

Windows アプリを閉じても、NanoC6 の電源と動作が維持されていれば Thread と Matter の購読が続きます。アプリ停止中の操作や、購読開始時に届いた過去のイベントは再生しません。NanoC6 の再起動後も、Windows を起動したりホイールを押したりせずに再接続・再購読できます。

この実験は **NanoC6 が唯一の Thread ルーターで、子機は BILRESA 1 台だけの専用ネットワーク** で使用してください。起動直後に NanoC6 がリーダーになります。他のボーダールーターや親機があるネットワークには参加させないでください。

## 登録済みのリモコンを使う

以下の作業ディレクトリは `experiments/bilresa` です。コントローラーを設定済みなら Windows アプリだけを起動します。初回の移行は下の「NanoC6 に書き込む」と「登録済みの BILRESA を移行する」を参照してください。

通常の起動には Node.js、Bluetooth、Windows 側の登録フォルダーは不要です。COM ポートはデバイス マネージャーの「ポート (COM と LPT)」で確認します。省略時は COM8 です。VMware では USB を割り当てたゲスト側の COM 番号を使用してください。

```powershell
$env:MYTOYS_NANOC6_PORT = 'COM8'
.\Bilresa\bin\Release\net10.0-windows\Bilresa.exe
```

### 接続状態を確認する

- 画面下部に NanoC6 の起動 ID、稼働時間、直近のリセット原因、Thread の役割、子機数、最後の子機通信からの秒数、SRP 登録状態を表示します。起動 ID が同じで稼働時間が増えていれば、その間に NanoC6 は再起動していません。電圧の瞬断そのものは測定できません。
- 「USB 接続待ち」では同じ COM ポートに自動で再接続します。「リモコン待ち」では子機の再参加を待ちます。「接続中」は宛先の確認、認証、購読開始のいずれかを処理中です。「受信中」になってから操作してください。
- 再起動後は、前回認証した宛先と子機が Thread に登録したアドレスが一致すれば、SRP の再登録と並行して CASE 認証を進めます。新しい SRP 登録を受け取ると、その宛先を使います。機種の確認と購読が完了すれば、SRP 再登録の完了前でも「受信中」になります。
- アプリを閉じた状態で `.\netprobe\out\monitor.exe --status` を実行すると、設定を書き換えずに状態を取得できます。`DEVICE` に続く値は、稼働ミリ秒、起動 ID、ESP-IDF のリセット理由番号、Thread の役割、子機数、最終通信からの秒数（子機 0 台の場合は 0）、SRP 稼働の有無、Matter サービス登録の有無、COM ポートです。後ろの 2 つのフラグは 1 が有効です。
- 2 行目の `MATTER` は、`empty` が登録待ち、`waiting` が子機待ち、`case` が認証中、`subscribe` が購読開始中、`live` が受信中、`retry` が再試行待ち、`failed` が設定エラーです。`live` の `detail` は合意した最大報告間隔（秒）です。`reports` は受信した報告数、`history` は転送を抑止した初回のイベント数、`events` は接続後の受信イベント数、`retries` は再試行回数です。各カウンターは NanoC6 の起動からの累計です。
- `liveSinceMs` は現在の購読が成立した時点、`lastReportMs` は最後に報告を受けた時点を NanoC6 の起動からのミリ秒で示します。Windows アプリを閉じて開き直したときに、起動 ID と `liveSinceMs` が同じなら、同じ購読を継続しています。
- `startup.jsonl` には親機の状態変化を `DEVICE`、Matter の状態を `matter_live` などの名前で記録します。`LIVE 0` は全グループの受信が可能な状態です。各行の `elapsedMs` はアプリ起動からの経過ミリ秒です。

### 調整値を変える

- 通常は回し始めの 1 目盛りをすぐ反映します。以降は約 0.5 秒ごとの増加分が 1〜5 目盛りなら 1 倍、6〜9 目盛りなら 2 倍、10 目盛り以上なら 3 倍で調整値を変えます。たとえば 7 目盛りの増加で調整値は 14 変わります。
- リモコンの累積回数が上限の 18 に達した通知では、増加分が小さくても直前の倍率を下げません。次の操作や逆方向への切り返しは 1 倍から始まります。ホイールの状態欄には直近の倍率を表示します。
- 数値とスライダーは同時に更新します。連続回転の開始通知が繰り返し届くと、回数が届くまで 1 目盛り先を「予測」として表示します。予測は確定値に加算しません。
- 狙った値に近づいたら「微調整（1 ずつ）」をオンにします。次の回転開始通知から、まとめて届く回転量にかかわらず 1 ずつ変わります。連続回転中は約 0.5 秒に 1 回です。設定を切り替えても受信済みの分は再計算しません。
- 切り返した後に旧方向の回数や完了通知が届いても、調整値と操作表示は変わりません。「最近の操作」の回数はリモコンから届いた累積回数です。

### 受信するグループを選ぶ

NanoC6 起動時の受信対象は「すべて」です。受信中に 1・2・3 のいずれかを選ぶと、NanoC6 がそのグループの時計回り・反時計回り・押下だけを購読します。切替中は操作を受け付けません。「受信中」に戻ってから操作してください。Windows アプリを再起動しても NanoC6 が動いている間は選択を維持します。

接続や受信対象の切替後は、ホイールを操作するまで「最後に操作したグループ」の番号は「—」になり、画面の LED は消灯します。ボディだけを押しても切替通知は届きません。本体で選択中のグループはリモコンの LED で確認してください。

起動と購読切替は `%LOCALAPPDATA%\MyToys\Bilresa\startup.jsonl`、操作は同じフォルダーの `operations.jsonl` に追記します。回転では受信した累積回数（`count`）、倍率を掛ける前の目盛り数（`increment`）、倍率（`multiplier`）、微調整の有無（`fineStep`）、確定値（`before`・`after`）、予測値（`preview`）を記録します。無視した通知は `ignored: true` で識別できます。

## ビルド

Windows x64、PowerShell 7、.NET 10 SDK、CMake 4、Ninja、LLVM-MinGW UCRT x64 を使用します。LLVM-MinGW の `bin` は実行時にも PATH に含めてください。

```powershell
cmake -S netprobe -B netprobe/out -G Ninja `
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build netprobe/out --target monitor
dotnet build Bilresa -c Release
```

### NanoC6 に書き込む

[ESP-IDF の検証に使ったリビジョン](https://github.com/espressif/esp-idf/tree/fb093e5867370251c1285714abc537663ca48133) をサブモジュール込みで用意し、ESP32-C6 用ツールと Rust を導入します。ESP-IDF の PowerShell で Cargo と rustup が使えることを確認します。WPF と COM ポートを使うプログラムは閉じます。既存の NanoC6 では先にフラッシュ全体と Windows 側の登録情報を安全な場所にバックアップしてください。

ビルド時に [OpenThread の指定リビジョン](https://github.com/openthread/openthread/tree/f68b169415a074bb7e18caf8c2c30a52b70654ef) の `mle_ftd.cpp` を [restore.cmake](firmware/config/restore.cmake) でビルド先に複製し、休止中の子機向けの更新要求をリーダー起動時に予約します。変更はこのファームウェアのみに適用されます。SDK のファイルは書き換えません。

```powershell
$env:MYTOYS_NANOC6_PORT = 'COM8'
$env:IDF_TARGET = 'esp32c6'
rustup target add riscv32imac-unknown-none-elf
idf.py -C firmware build
```

- この実験の旧 RCP または Thread 親機と同じ起動ローダーとパーティション構成（4 MB、factory が `0x10000`、1 MB）を確認できた場合は、`idf.py -C firmware -p $env:MYTOYS_NANOC6_PORT app-flash` でアプリ領域のみを書き換えます。設定を保存した NVS は消去しません。
- 新品の NanoC6 には `idf.py -C firmware -p $env:MYTOYS_NANOC6_PORT flash` で起動ローダーとパーティションテーブルも書き込みます。

## 登録済みの BILRESA を移行する

登録した Windows ユーザーで、Node.js 24 を使用します。`thread.dpapi` と `controller` が入っているフォルダーを指定します。ホストとゲストの両方に複製がある場合は、登録時に使った側で一度だけ実施してください。

```powershell
$env:MYTOYS_THREAD_STATE = Read-Host '登録情報のフォルダーの絶対パス'
npm ci --prefix controller
```

すでに NanoC6 が Thread の親機だった場合は次の `--provision` を省略します。旧 RCP から移行するときだけ、Windows に保存した Thread 設定を転送して `PROVISIONED` を確認します。

```powershell
$monitor = (Resolve-Path netprobe/out/monitor.exe).Path
Push-Location $env:MYTOYS_THREAD_STATE
try {
    & $monitor --provision
} finally {
    Pop-Location
}
```

### Matter コントローラーを登録する

`--status` の `DEVICE` 行の末尾が `1 1 COM番号` で、2 行目が `MATTER empty` になってから実施します。スクリプトは Thread の拡張 PAN ID と BILRESA のサービス名を照合します。NanoC6 が生成した公開鍵に、既存の認証局が同じ Fabric ID とコントローラーの Node ID で証明書を発行します。登録済みのコントローラーへの上書きは拒否します。

```powershell
.\netprobe\out\monitor.exe --status
node controller/install.mjs
.\netprobe\out\monitor.exe --status
```

`INSTALLED` は設定の保存完了です。`MATTER live` になると購読が成立しています。以降は Windows アプリだけを起動します。以前の Windows コントローラーから同じ ID で同時に接続しないでください。

USB では登録時に Fabric の共有鍵を転送します。信頼できる PC と NanoC6 を直接接続してください。認証局の秘密鍵は Windows に残り、NanoC6 の運用秘密鍵は本体で生成・保存します。Windows の Thread 設定はユーザーごとの DPAPI で保護します。NanoC6 は Thread と Matter の設定、CASE の再開情報、認証済みの宛先、初回報告で確認済みのイベント番号を不揮発メモリ（NVS）に保存します。この実験ではフラッシュ暗号化を有効にしていません。本体とバックアップ、Matter の `controller` フォルダーは認証情報として管理してください。

## 新しく登録する場合のみ

未設定の親機、空の登録フォルダー、Node.js 24、Windows の Bluetooth LE を使います。既存の登録を移行する場合はこの操作は不要です。

```powershell
$env:MYTOYS_NANOC6_PORT = 'COM8'
$env:MYTOYS_THREAD_STATE = Join-Path $env:LOCALAPPDATA 'MyToys/BilresaThread'
npm ci --prefix controller
New-Item -ItemType Directory -Path $env:MYTOYS_THREAD_STATE -ErrorAction Stop
$monitor = (Resolve-Path netprobe/out/monitor.exe).Path
Push-Location $env:MYTOYS_THREAD_STATE
try {
    & $monitor --create
} finally {
    Pop-Location
}
```

`PROVISIONED` を確認後、BILRESA をペアリングモードにし、QR コードから読み取った `MT:` で始まる文字列をマスク入力します。`monitor.exe --pair` は Thread 設定を親プロセスに渡すので、必ず `pair.mjs` から起動してください。

```powershell
Push-Location controller
try {
    Read-Host 'Matter QR' -MaskInput | node pair.mjs
} finally {
    Pop-Location
}
```

`COMMISSIONED` が表示されたら、同じ PowerShell で「Matter コントローラーを登録する」を実施します。セットアップコードや登録情報を Git やログに残さないでください。
