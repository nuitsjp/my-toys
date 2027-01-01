# my-toys 引き継ぎ｜NanoC6をUSB接続してWindowsをMatterリモコンで操作する

調査日 2026-12-20　対象 [nuitsjp/my-toys](https://github.com/nuitsjp/my-toys)　以下は実機検証前の調査記録です。

現在の BILRESA 実験では NanoC6 が Thread の親機と Matter コントローラーを兼ねます。初回登録には Windows の Bluetooth LE を使い、普段の操作は USB で受信します。起動、移行、ペアリングには [BILRESA 実機検証の手順](../experiments/bilresa/README.md) を使用してください。

## 次のセッションへの依頼

> my-toys は複数のツールを収めるWPFアプリです。その一機能として、Matter over Threadリモコンのボタン押下でWindowsを低遅延に操作できるようにしてください。構成①を採用済みです。M5Stack NanoC6をUSB接続のRCPとして使い、PC側はWindowsネイティブで完結させます。最初に下記の手順1〜3で技術的な成立性を検証し、確認できた範囲から実装してください。実機がない場合は、ビルドや記録データを使ったテストと実機確認を明確に区別してください。

[確認したmain](https://github.com/nuitsjp/my-toys/tree/09ba0bc0d2af3da32a5263d06a5c46b7866eb0fc) には README.md と MIT LICENSE のみ。着手時に最新の構成と指示を読む。WPF以外のフレームワーク、.NETの版、配布方法は未決定。まずWindows 11 x64、C#と必要な範囲のネイティブC++で検証する案。共通プラグイン機構の設計は今回の対象外。

## 決定事項と最大の未解決点

- PCとNanoC6はUSBで接続する。別のThreadドングル、外部ハブ、Wi-Fi中継、クラウド、Home Assistant、Linux VM、WSL、Dockerに依存しない。初期登録にはPCのBluetooth LEを使う想定。
- 対象例は[IKEA BILRESA デュアルボタン](https://www.ikea.com/jp/ja/p/bilresa-remote-control-white-smart-dual-button-50617868/)。実機の型番とファームウェア、ボタンの割り当て、許容遅延は未確定。
- **最も大きい作業は、WindowsでOpenThreadを動かし、Matter SDKからそのネットワークに到達し、機器を発見できるようにすること。** そのまま導入できるWindows用の一式は今回確認できなかった。構成全体の動作や遅延は保証できない。

```text
リモコン ── IEEE 802.15.4 ── NanoC6（ESP-IDF ot_rcp）
                                │ USB Serial/JTAG、Spinel over HDLC
Windows PC                      │
  OpenThreadホスト（FTD）────────┘  Thread網の形成、子機の収容、SRP登録の受理
        ↕ IPv6/UDP とサービス発見の接続部分【要検証・開発】
  Matter Controller                 BLE初期登録、CASE接続、イベント購読
        ↓ InitialPress
  my-toys（WPF）                    割り当てを参照し、SendInputで操作
```

[RCP方式](https://openthread.io/platforms/co-processor)ではPC側がThreadスタックを実行する。COMポートに流れるのは無線制御とフレームであり、ボタン名やMatterイベントを直接読み出せない。PC自身だけが利用するため、他のLAN機器への転送は不要。外部Border Routerが一般に担う到達性とサービス発見の機能はPC内で満たす必要がある。

## 検証と実装の順序

### 1. Windowsで二つの依存関係を先に確認する

- [OpenThread](https://github.com/openthread/openthread/tree/8a8724ac229cf421a953230354b2642e1b4c7bc4) のFTD（Full Thread Device）と [RadioSpinel](https://github.com/openthread/openthread/tree/8a8724ac229cf421a953230354b2642e1b4c7bc4/src/lib/spinel) をWindows向けにビルドする。POSIX用のシリアル処理とイベントループをそのまま使える前提を置かない。まずホスト用の小さな検証プログラムで、COM入出力、HDLC、タイマー、乱数、設定保存、タスクレット処理に必要な移植範囲を特定する。Spinelの実装は既存ライブラリを活用する。
- Matter側の候補は [matter.winrt](https://github.com/dotMorten/matter.winrt/tree/f20d53c0b17859ea6f961d4b93de79ae700c2386) と同リポジトリが指定するネイティブSDK。C#からコントローラー生成、Thread用BLE登録、イベント購読の各APIを参照できることをビルドで確認する。WinUIのサンプルをWPFに持ち込む必要はない。WPFからのWinRT起動とDLL配置も確認する。
- **版に注意。** [GitHub配布版の定義](https://github.com/dotMorten/matter.winrt/blob/v0.1.0-preview.8/winrt/Matter.Windows.Controller.idl)には `SubscribeEventAsync` があるが、下記の `ThreadNetworkCredentials` は見当たらない。[調査時の開発版IDL](https://github.com/dotMorten/matter.winrt/blob/f20d53c0b17859ea6f961d4b93de79ae700c2386/winrt/Matter.Windows.Controller.idl)には両方ある。開発版と対応するサブモジュールからローカルパッケージを作る方針で確認し、動いたコミットを記録する。API定義の存在だけでは動作を判断できない。
- [Windows版Matter SDKの対応範囲](https://github.com/richiemsft/matterforwindows/releases/tag/windows-preview-2026-09-24)は外部Thread Border Router経由。WinRTを追加してもUSB RCPを管理する機能は得られない。

**通過条件**　WindowsでOpenThreadホストを起動でき、WPF側から必要なMatter APIが呼べる。未実装の部分は個別に記録する。

### 2. NanoC6のUSB通信とThread網を検証する

[M5Stackの仕様](https://docs.m5stack.com/en/core/NanoC6)と[Espressifのot_rcp](https://github.com/espressif/esp-idf/tree/master/examples/openthread/ot_rcp)を参照する。ESP-IDFのPowerShell環境で、新しいビルド用ディレクトリ構成から次を試す。書き込みでNanoC6の既存ファームウェアが置き換わるため、対象機とCOM番号を確認する。

```powershell
Set-Location "$env:IDF_PATH/examples/openthread/ot_rcp"
idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci.rcp_usb" set-target esp32c6
idf.py build
# COM7は実機のポート番号に置換
idf.py -p COM7 flash
```

- 生成した `sdkconfig` の `CONFIG_OPENTHREAD_RCP_USB_SERIAL_JTAG=y` を確認する。[NanoC6向けの既存例](https://github.com/ciniml/m5stack_matter_examples)のRCP既定値はGrove側のUART。USB直結では上記のUSB設定を使う。[USB送信欠落の報告](https://github.com/espressif/esp-idf/issues/19343)があるため、[修正 fb093e5](https://github.com/espressif/esp-idf/commit/fb093e5867370251c1285714abc537663ca48133)を含む版を候補にし、長時間動作を確認する。
- シリアルモニターを閉じ、WindowsホストからRCPをリセットし、Spinelのバージョン、機能、RCP API互換性を確認する。ホストのFTDで専用のActive Operational Datasetを初回だけ生成し、IPv6とThreadを開始する。単独の網でLeaderになることを確認する。
- 以降は保存済みの同じDatasetを復元する。COM番号が変わっても、再接続のたびに新規ネットワークを作らない。

**通過条件**　実機でRCPとの往復、Leaderへの遷移、USB再接続後の同一ネットワーク復帰を確認する。Leaderになった段階ではMatter通信はまだ未確認。

### 3. IPv6の到達性と機器発見を別々に検証する

Windows側SDKは通常のIP通信を使用する。以下は実装候補で、検証済みの組み合わせではない。

1. **IPv6/UDP**　[OpenThread IPv6 API](https://openthread.io/reference/group/api-ip6) の `otIp6Send` と `otIp6SetReceiveCallback` を、例えば [Wintun](https://www.wintun.net/) の仮想インターフェイスに接続する。Windows側の送信元IPv6アドレス、Thread側からの戻り経路、インターフェイス選択を確認する。アダプターの作成だけでは疎通しない。ドライバー導入権限と再配布条件は採用前に確認する。
2. **サービス発見**　[OpenThreadの解説](https://openthread.io/codelabs/openthread-border-router)に従い、Thread側でSRPサーバーを有効にする。リモコンの登録からMatter運用サービス `_matter._tcp` のインスタンス、IPv6アドレス、ポートを取得し、Windows側のDNS-SD解決に反映する。SRP登録がWindowsのmDNSに自動で現れるとは限らない。必要ならネイティブSDKの名前解決部分を接続する。仮想NICだけで完結するかが検証点。
3. **切り分け**　試験用ThreadノードがあればUDP往復とサービス解決を先に確認する。リモコンしかない場合は手順4の登録中に、子機の参加、SRP登録、名前解決、CASE通信の順にログで確認する。電池機器の応答性をpingだけで判定しない。

**通過条件**　Windows上のMatterコントローラー自身が対象機のアドレスを解決し、運用時の暗号化セッション（CASE）を確立できる。BLE登録の途中まで進むだけでは不十分。

### 4. リモコンを登録して押下を受信する

- 初回はPCのBLEと機器のMatterセットアップ情報を使う。開発版IDLでは `otDatasetGetActiveTlvs` で得た有効長のバイト列を `ThreadNetworkCredentials` に渡し、`BleNetworkCommissioningParameters.Thread` に設定して `MatterControllerNetworkCommissioning.CommissionBleAsync` を呼ぶ。PC側の保存先を固定し、再起動時も同じMatter Fabricと登録済みノードを利用する。Dataset、セットアップコード、秘密鍵をログやGitに含めない。
- DescriptorのPartsListとServerList、SwitchのEventListを読み、ボタンごとのEndpointと対応イベントを実機から特定する。[BILRESAの観測例](https://community.openhab.org/t/matter-binding/164601/405)ではEndpoint 1と2で押下を確認できる。固定値にしない。
- [Switchクラスターの定義](https://github.com/project-chip/connectedhomeip/blob/master/src/app/zap-templates/zcl/data-model/chip/switch-cluster.xml)は `0x003B`、`InitialPress` は `0x01`。低遅延の単押しでは `MultiPressComplete` の確定を待たない。連打や長押しでも最初の押下が即時に発火する仕様になる。
- `EventPath(endpointId, 0x003B, 0x01, true)` を用いて `SubscribeEventAsync` を呼び、最小報告間隔は0秒を要求する。実際の通知頻度は機器依存。`ReportReceived` で受信し、購読オブジェクトを保持する。初回の履歴と再購読時の重複を除き、過去の押下でWindowsを操作しない。Fabric、Node、EventNumberを区別し、複数Endpointの通知順もテストする。

### 5. WPFへ統合し、実測する

- 最初の動作例は2ボタンを音量上下に割り当てる。ユーザーのログオンセッションで[SendInput](https://learn.microsoft.com/ja-jp/windows/win32/api/winuser/nf-winuser-sendinput) を使い、キー押下と解放を1組送る。戻り値を確認する。権限の高いアプリへの入力にはUIPIの制約がある。
- 受信と入力処理は画面更新から分離する。WPFには接続状態、登録、直近の受信と操作結果を表示する。画面を切り替えても購読を重複させず、終了時に購読とCOMポートを解放する。
- 単押し、連打、長時間待機後の初回、アプリ再起動、USB抜き差し、スリープ復帰で欠落・二重入力・勝手な再生を調べる。実機なしでも記録したイベント列で重複排除とキー変換をテストできる。
- PC内の「イベント受信からSendInput呼び出し」は単調時計で測る。「物理押下から画面反応」は高速度撮影などで別に測る。測定回数、中央値、95パーセンタイル、最大値、欠落数を記録する。公開ログのイベント間隔は物理押下からの遅延を示さない。

**最初の実用判定**　外部ハブやLinux環境を起動せず、1回の押下で意図した操作が1回だけ発生し、再起動後も再ペアリングなしで使えること。遅延の合格値は未決定なので、実測値と試験条件を報告する。
