# Synergos C++ 再設計 — 複数通信手段の層 (transports)

- 作成日: 2026-12-13
- 対象: Synergos ブランチ `design/cpp-multi-transport-ipfs`
- 関連文書: 本書は 2026-12-13 の利用者決定 (C++20 への作り直し、QUIC 以外の通信手段の追加、IPFS 形式の内容) を受けた C++ 再設計 3 本のうち「通信手段の層」を持つ。並行する 2 本は `spec/plan/redesign-cpp-ipfs-content.md` (IPFS 内容形式とストリーム。CID・UnixFS/DAG・CAR・Bitswap 相当) と `spec/plan/redesign-cpp-architecture.md` (C++ 全体構成と移行計画。実行器・モジュール配置・移行順)。既存の正本 `spec/plan/redesign-security.md` (以下 security) と `spec/plan/redesign-transfer-efficiency.md` (以下 transfer) の契約・オーナー決定 1〜9 に従い、食い違う箇所は [変更提案] として §3.11 に差分で書く。
- 根拠資料: security §3.3 D-03・§4.2 M02 (SPEC-SY-hlo2-session-binding)・§4.3 M03・§4.6 M06 (SPEC-SY-relay-auth)・§4.11 M11・§4.18 M21・§4.19 M22・§4.20 M23、transfer §3.8 D-T08・§3.9 D-T09・§3.17 D-T21・§4.6 M06 (SPEC-SY-peer-wire)・§4.7 M07 (SPEC-SY-txf2)・§4.8 M08・§4.10 M10・§4.11 M11・§4.12 M12 (SPEC-SY-relay-v2)・§5 (flag day)、`spec/plan/cpp-migration.md`、`spec/feature/native-contracts.md` (SPEC-SY-native-local-transport ほか)、`spec/feature/native-trust.md`、`spec/feature/content-http.md`、既存 C++ の `synergos-ipc/native/` (`local_stream_windows.cpp` の SID 照合、`local_stream_posix.cpp` の SO_PEERCRED / getpeereid)。現行 Rust の `synergos-net/src/{quic,conduit,mesh,relay,tunnel}` と `synergos-relay/src/` は置き換え対象として参照するだけで、変更しない (オーナー決定 6)。
- 規範文の書き方: 新しい契約は `- 契約 SPEC-SY-transport-<name> (正本: 本書)` の行と、その直後の英語の引用ブロックで書く。既存 ID は再定義しない。`spec/contracts/registry.json` への登録は 3 本の統合時に行う。

## 0. 結論 (先に)

- **層の切り方**: 上位 (peer-wire の stream 種別、TXF2、SYNC、IPFS 側の Bitswap 相当や CAR stream) は「認証済みの PeerSession 上の多重化された Stream」だけを見る。どの通信手段 (carrier) を通ったかは見ない。carrier は QUIC・TCP+TLS 1.3・WSS・WebTransport・WebRTC DataChannel・同一機内の peer 転送の 6 種。LAN 直結は carrier ではなく「同一拠点の host 候補を QUIC / TCP で使うこと」として扱う。Stream の意味 (双方向・単方向・半閉鎖・RESET・STOP_SENDING・優先度・逆圧) は全 carrier で同じにする (SPEC-SY-transport-stream-semantics)。
- **多重化**: QUIC と WebTransport はそれぞれの stream を使う。TCP+TLS・WSS・WebRTC・同一機内の peer 転送は、自前の最小 mux **SMX1** を使う (SPEC-SY-transport-smx)。Yamux と HTTP/2 には優先度・逆圧・上限の点で足りないところがある。QUIC を TCP の中に入れる案は 10 GbE LAN で kernel TCP の利点 (transfer D-T21) を失う。WebRTC の DataChannel は半閉鎖・RESET と STOP_SENDING の区別・単方向 stream を持たないので、信頼・順序付きの DataChannel 1 本を byte stream とみなし、その上で SMX1 を流す (1 メッセージ ≤256 KiB)。
- **認証の束縛**: 識別は HLO2 (自己署名 Ed25519 証明書の双方向 pin、ALPN `synergos/2`、最初の stream の SESS) に一本化する。carrier ごとに次の 4 つの束縛方式の 1 つを割り当てる (SPEC-SY-transport-session-profiles)。どの方式も、裸の署名 Hello を受け付けない。
  - QUIC と TCP+TLS は外側の TLS 1.3 で直接 mTLS する。
  - native 同士の WSS と WebTransport は、外側 TLS の内側で TLS 1.3 mTLS をもう一度張る。途中の proxy や CDN が外側 TLS を終端しても、端から端まで HLO2 が保たれる。
  - WebRTC は、署名した DTLS fingerprint と新しい nonce で束縛する (SPEC-SY-transport-webrtc-binding)。
  - 同一機内の peer 転送 (同じ機械・同じ OS ユーザーの、別 node_id のノード同士。例: デスクトップのノードと同じ機械の AI エージェント用ノード) は、OS の同一ユーザー検証に、ノード鍵による nonce 署名を足す。1 node = 1 プロセスなので、同じ node_id 同士の接続は存在しない。
- **ブラウザ参加者**: admin-ui は control の HTTP だけを使い、データ面には入らない。ブラウザがデータ面の peer になる `web` 区分は、読取専用・中継不可・保持不可・publish 不可に限る。Cernere が新しく発行する短寿命の web-session 会員証を前提とし、既定では無効にする (SPEC-SY-transport-web-peer、TQ4)。
- **経路選択**: transfer M11 の happy-eyeballs (予算 3 秒) を carrier 方向に広げる。順序は 前回成功した経路 → LAN 直結 → QUIC → TCP+TLS → WSS → WebRTC → relay v2 で、各段を時間をずらして並走させ、最初に認証まで終わった経路を使う。同時に使う primary 経路は peer の組あたり 1 本にする。経路の格上げは、新しい経路で HLO2 を最初からやり直し、SESS の `migrate: prev_session_id` で両端が合意した移行として扱う (同じ PeerId と、再検証した LCT が条件)。合意した移行は重複解消 (dedup) の対象にしない。ある carrier を失ったら別の carrier で HLO2 を最初からやり直し、TXF2 の範囲再開と SYNC の照合で続きから進める。`migrate` も `resume` も bearer として扱わない (SPEC-SY-transport-path-selection)。relay v2 は QUIC の暗号文だけを中継する。relay の下層には WSS (TCP 443) を許すが、TCP+TLS+SMX のセッションは relay に載せない。
- **2026-12-11 レビュー指摘の構造的な解消**:
  - Hello の再生: どの carrier の束縛も TLS の transcript か新しい nonce に依存するので、再生できる Hello は存在しない。
  - 直列 accept: acceptor は `acceptor.serve(scope, handler, limits)` の形で、受けた接続を `task_scope` に spawn するだけにし、待たない (全体構成文書の SPEC-SY-arch-structured-concurrency)。上限は carrier 共通の保留セマフォで持つ (SPEC-SY-transport-limits)。
  - 同時 dial で両方閉じる: 時間窓を置かず、常に「PeerId の小さい側が dial したセッションを残す」。両端が同じ入力から同じ答えを出すので、必ず 1 本だけ残る (SPEC-SY-transport-session-dedup)。
  - relay の 64 MiB メッセージと無認証: 認証前に受けるのは 4 KiB の join 1 通だけにし、中継 frame は 2 KiB 以下にする。
- **依存**: QUIC は ngtcp2 (sans-IO。relay と WSS の上でも同じ QUIC を回せる)、TLS は OpenSSL 3.5 系 LTS (Ed25519 証明書・exporter・kTLS が使える)、WebRTC は libdatachannel、WebSocket は自前の RFC 6455 codec と llhttp、mDNS は自前の最小 responder を推奨する。どれも URL + `URL_HASH SHA256` でピン留めし、`deps-approvals.json` (security M29) に記録する。OpenSSL はビルドに Perl (Configure) と、Windows では NASM が要るので、`SYNERGOS_DEPS_PREFIX` での事前ビルドを必須にする。msquic は Windows の Schannel で Ed25519 証明書を扱えず sans-IO でもないので、第 2 候補にする (TQ1)。
- **段取り**: transport 抽象と TCP+TLS (TLS のピン留めを含む) は XP1a として、全体構成文書の S3 (control・custody の HTTP) より前に置く。QUIC と HLO2 は XP1b として S4 に置く。
- **着地**: peer のデータ面はすべて `synergos/2` の flag day (transfer §5.2) の中に入れる。後から足す carrier は SESS の `caps` の bit で交渉するので、2 回目の flag day は要らない。owner 決定 7 により、C++ relay が受入ゲートを通るまでは、新しい listener (TCP / WSS を含む) も tailnet IP にだけ bind する。

## 1. 背景・ゴール・非ゴール

### 1.1 背景

- 2026-12-13 の利用者決定: Synergos を Rust から C++20 へ作り直す (`spec/plan/cpp-migration.md`、ネイティブ実装は各モジュールの `native/`)。通信手段を QUIC 以外にも足す: (1) TCP + TLS 1.3 (+多重化)、(2) WebSocket / WebTransport、(3) WebRTC DataChannel、(4) LAN 直結 (mDNS 発見) と同一機内のローカル転送 (IPC / 共有メモリ)。本書ではこの (4) の後半を「同一機内の peer 転送」(同じ機械・同じ OS ユーザーの別 node_id のノード同士) と呼ぶ。内容は IPFS の形式を採るが、公開 IPFS 網と公開 DHT にはつながない。会員認証は Cernere のまま。
- 既存の正本は QUIC だけを前提にしている。HLO2 は "QUIC with TLS 1.3 mutual authentication" (security §4.2)。relay は「QUIC 優先、WSS は代替」(SPEC-SY-relay-v2) で、WSS の上を流れるのも QUIC の datagram である。transfer D-T21 は「LAN 10 GbE と DC の大量転送は kernel TCP 上の custody HTTP も許す」と書くが、peer 同士の TCP 経路は定義していない。
- 現行 Rust で通信手段を足すと、次の欠陥がそのまま増える (2026-12-11 レビューと security の発見)。

| # | 欠陥 | 根拠 (現行) | 本書での扱い |
|---|---|---|---|
| R1 | Hello を再生できる。server nonce・TLS 束縛・`ts_ms` の検査が無い | `synergos-net/src/quic/hello.rs:42-49`, `:93-102` (SEC-CR-01) | §4.3。全 carrier で束縛を TLS transcript か新しい nonce に依存させる |
| R2 | accept が HLO1 の 5 秒待ちで直列になり、半開きの 1 接続が全体を止める | `synergos-net/src/quic/mod.rs:437-465` (SEC-DA-01) | §4.7。受付ループは handshake を待たない (`acceptor.serve(scope, handler, limits)`)。carrier 共通の保留セマフォ |
| R3 | 同時 dial で両方閉じる。`store_connection` が無条件に上書きし、双方が相手の接続を `superseded` で閉じる | `synergos-net/src/quic/mod.rs:294`, `:329-335` | §4.5。PeerId の大小による決定的な tie-break |
| R4 | relay が既定 64 MiB の WS メッセージを受ける。join に認証が無く、`idle_timeout_secs` は使われていない | `synergos-relay/src/server.rs:156,160`, `synergos-relay/src/config.rs:17-18,34` (SEC-DA-09, SEC-CR-14) | §4.6、§4.7。認証前は 4 KiB、中継 frame は 2 KiB 以下 |

- 既存の C++ (`synergos-ipc/native/`) は、同一機内の同一ユーザー検証を Windows では server プロセスの token SID の照合 (`SECURITY_IDENTIFICATION` で impersonation を渡さない)、POSIX では SO_PEERCRED / getpeereid と socket の所有者・種別の検査で実装済みである (SPEC-SY-native-local-transport)。本書の同一機内の peer 転送はこの方式をそのまま引き継ぐ。

### 1.2 ゴール (測定可能な到達条件)

計測プロファイルは transfer §1.2 と同じ (`lan`、`wan30`、`wan100`、`wan100-loss`)。これに `udp-blocked` (UDP をすべて落とし、TCP 443 だけを HTTP CONNECT proxy 経由で許す) と `tls-inspect` (TLS を終端して再署名する proxy) を足す。「(推定)」は T0 / XP0 のベースライン計測で置き換える。

| # | ゴール | 目標値 | 受入試験 |
|---|---|---|---|
| XG-01 | UDP 遮断網での到達 | `udp-blocked` で、directory に載る peer との認証済みセッションを **p95 3 秒以内** に確立 (WSS か relay の WSS 経由) | AT-SY-TP-01 |
| XG-02 | TCP+TLS+SMX の throughput | `lan` で 4 GiB 1 本 **≥5 Gbps** (TG-03 と同値)。`wan30` で同一ホスト間の素の TLS 1.3 / TCP の **≥90 %** | AT-SY-TP-02 |
| XG-03 | セッション確立の往復 | QUIC: 1 RTT + SESS。TCP+TLS: 2 RTT + SESS。native の WSS: 外側 TLS 2 RTT + upgrade 1 RTT + 内側 TLS 1 RTT + SESS 以下。どの carrier でも stream ごとの認可の往復は **0** (security E1) | AT-SY-TP-03 |
| XG-04 | 束縛の破り | 全 carrier で、Hello・SESS・DTLS fingerprint 署名・web の challenge 応答の再生と転送による認証成功が **0 件** (`tls-inspect` を含む) | AT-SY-TP-04〜07 |
| XG-05 | 受付の独立性 | どの carrier でも、認証しない接続 64 本で、他の接続の受付が **1 秒以上** 遅れない。全 carrier を混ぜて 500 クライアントを **10 秒以内** に受け入れる (TG-11) | AT-SY-TP-08 |
| XG-06 | 同時 dial | 同時 dial 1000 回 (遅延・到着順・両端の時計のずれを乱数で変える) のすべてで、生き残るセッションが **ちょうど 1 本** で、それが PeerId の小さい側が dial したものである。両方閉じる・両方残る・両端で残す方が食い違うが **0 件**。合意した経路移行 (`migrate`) が dedup で閉じられる件数も **0** | AT-SY-TP-09 |
| XG-07 | carrier の切替 | primary の carrier を落としてから **10 秒以内** に別の carrier で再認証して転送を再開する。再送は切替時点で未確認だった範囲だけ (TXF2 の 16 KiB group 単位) | AT-SY-TP-10 |
| XG-08 | 資源の上限 | 認証前の接続 1 本あたりの確保が **≤64 KiB** (TLS 状態を除く)。peer あたりのメモリが、使う carrier の本数によらず `limits.peer_memory_bytes` (既定 64 MiB、M21) を超えない | AT-SY-TP-11 |
| XG-09 | LAN 発見の漏えい | mDNS の DNS record (instance 名・ホスト名・TXT・SRV) に、PeerId・card_hash・ホスト名・利用者名などの固定識別子が **0 個**。record の内容だけからは、鍵を持たない観測者が 10 分の epoch をまたいで同じノードを結び付けられない。L2/L3 のアドレス (送信元 IP・MAC) による結び付けは本ゴールの範囲外で、残存リスクとして §4.8 に書く | AT-SY-TP-12 |
| XG-10 | 同一機内の peer 転送 | 同じ機械・同じ OS ユーザーの別 node_id のノード同士の共有メモリ転送が **≥4 GB/s** (推定)。別 OS ユーザーからの接続の成功は **0 件** | AT-SY-TP-13 |
| XG-11 | web peer の権限 | `web` 区分のセッションで、publish・HEAD の送信・relay・保持 (HAVE 応答)・JOIN1 ホスト・history の操作が成功する件数が **0** | AT-SY-TP-14 |

### 1.3 非ゴール

| 範囲 | 扱い | 判断者 |
|---|---|---|
| 公開 IPFS 網・libp2p との相互運用 (multistream-select、libp2p Noise / TLS、Yamux の libp2p 版、公開 DHT) | しない。内容の形式だけを IPFS に合わせる (`redesign-cpp-ipfs-content.md`)。DHT1 は移さない (security D-23、transfer M10) | 利用者決定 (2026-12-13) |
| 標準 TURN サーバとの互換 | しない (transfer D-T09 で B を不採用)。後から `relay_v1` の bit の下に足すことはできる | neco |
| Cloudflare Tunnel をデータ経路にすること | しない (transfer D-T09 A)。control と card の配布だけに使う | neco |
| QUIC multipath (IETF draft) と、1 本の stream を複数 carrier に分けて送ること | しない。複数の送信元に分けて並列化する仕組みは transfer M07 の swarm が持つ | 本書 §3.6 |
| 「信頼済み LAN」での平文・認証なしモード | 作らない。LAN でも HLO2 を必須にする | 本書 |
| 会員・名簿・web-session 会員証の発行 | Cernere だけが行う (オーナー決定 8)。本書は検証と依頼文 (§4.10 の依存) だけを持つ | Cernere オーナー |
| 実行器 (event loop・coroutine の型) とモジュール配置 | `redesign-cpp-architecture.md` が持つ (standalone Asio + C++20 coroutine、`task_scope`、SPEC-SY-arch-structured-concurrency)。本書のインタフェースはその型 (`synergos::exec::task<T>`、`synergos::result<T>`、`byte_buffer`) に合わせる | 全体構成の担当 |
| CID・ブロック・CAR の形式と Bitswap 相当の stream の中身 | `redesign-cpp-ipfs-content.md` が持つ。本書は Stream を提供するだけ | 内容形式の担当 |
| 現行 Rust への機能追加 | しない (オーナー決定 6) | neco |

## 2. 現状分析 — 足りない要素

| ID | 区分 | 現状 (根拠) | 影響 | 対応 |
|---|---|---|---|---|
| TP-GAP-01 | 欠落 | QUIC 以外の peer 経路が無い。UDP が塞がれた企業網・ホテル網・一部のクラウド実行環境からは、Tailscale の DERP 経由でしか到達できない (security M34、オーナー決定 7) | 外注先と Codex クラウドの一部で、P2P のデータ経路が作れない | M02 (TCP+TLS)、M03 (WSS)、M06 (relay の WSS) |
| TP-GAP-02 | 欠落 | stream の意味が quinn の API に直結していて、carrier をまたいだ抽象が無い (`synergos-net/src/quic/mod.rs`、`synergos-net/src/conduit/`) | carrier を足すたびに上位の stream 処理を複製することになる | M01 |
| TP-GAP-03 | 脆弱性 | R1〜R4 (§1.1) | 再生・受付停止・同時 dial の自滅・relay の飽和 | M04、M05、M07 |
| TP-GAP-04 | 設計ギャップ | mDNS の beacon は `{peer_id, card_hash}` を平文で流す設計である (SPEC-SY-directory の現行文) | 同じ LAN の第三者 (カフェ・共有オフィス・展示会場) が、ノードの身元と出入りを追跡できる | M08 と [変更提案] P3 |
| TP-GAP-05 | 欠落 | 同じ機械・同じ OS ユーザーで別 node_id のノードを動かすとき (例: デスクトップのノードと、同じ機械の AI エージェント用ノード) も、loopback の QUIC を通るので暗号化とコピーが無駄にかかる。1 node = 1 プロセスで、seed や chunk-store は同じプロセスの mode なので、同じ node_id 同士の通信はそもそも存在しない | 大きな学習データや checkpoint を同じ機械のノード間で渡すとき CPU を浪費する | M09 |
| TP-GAP-06 | 設計ギャップ | ブラウザ (admin-ui、将来の web viewer) がデータ面に触れる境界が定義されていない | ブラウザに長寿命の鍵や会員証を渡す実装が後から生まれる | M10 |
| TP-GAP-07 | 不整合 | 既存文書の上限が食い違っている。transfer M08 の `receive_window` は min(streams × 16 MiB, 256 MiB)、security M21 の peer あたりのメモリ予算は 64 MiB。`max_pending_handshakes` は transfer が 256、security が 64 (transfer Q18) | carrier を足すと、どちらの上限が効くかがさらに曖昧になる | M07 で「window は peer 予算で clamp」と定める。TQ8 |

## 3. 設計判断と選択肢の比較

評価軸は既存文書と同じ (5 が最良)。AI 学習量は、AI が既存の知識と資料で正しく実装できる度合い。主目的との一致度は「全 OS で、認可境界を保ったまま、どの網でも資産を共有できる」(`cpp-migration.md` の目的) への寄与。

### 3.1 D-X01 QUIC 以外の carrier での多重化

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. stream ごとに TCP+TLS 接続を 1 本ずつ張る (多重化しない) | 5 | 4 | 2 (handshake の往復と接続数が stream 数に比例する。SYNC の常駐 stream と TXF2 が別接続になる) | 2 |
| B. Yamux (libp2p / hashicorp の仕様) | 4 | 4 | 3 (優先度が無い。窓の既定は 256 KiB で、自動調整は実装に依存する。GOAWAY の意味が実装ごとに違う) | 3 |
| C. HTTP/2 (nghttp2) の stream | 3 | 3 | 4 (RFC 9218 の優先度と flow control はある。HPACK と擬似ヘッダが余計で、ブラウザからは双方向の raw stream として使えない。中間 proxy がバッファする) | 3 |
| **D. 自前の最小 mux SMX1 (QUIC の stream 意味を写した 12 B ヘッダの frame、credit 方式の flow control、優先度、上限は SETTINGS で宣言)** | 3 | 3 | 5 | 5 |
| E. QUIC の datagram を carrier の中に入れる (QUIC over TCP / WSS / DataChannel) | 2 | 2 | 4 (どこでも同じ HLO2 と stream が使える。ただし TCP の上で輻輳制御が二重になり、10 GbE で kernel TCP と kTLS の利点を失う) | 4 |
| F. WebTransport のネイティブ stream (HTTP/3) | 3 | 2 | 3 (下層は QUIC で、UDP が塞がれた網では使えない。ブラウザ向けには有効) | 4 (ブラウザ経路に限る) |

**採用: D を TCP+TLS・native の WSS・WebRTC (DataChannel 1 本の上)・同一機内の peer 転送 (制御チャネルの上) の多重化に使う (SPEC-SY-transport-smx)。F はブラウザの WebTransport 経路にだけ使う。E は relay v2 の中継経路にだけ使う (relay v2 は既に WSS の上で QUIC datagram を運ぶ契約なので、新しい方式ではない)。**

理由:

- SMX1 は QUIC の stream 意味 (双方向・単方向・FIN による半閉鎖・RESET・STOP_SENDING) をそのまま写す。そのため上位の peer-wire の stream 処理を carrier ごとに分けずに済む。
- 優先度と逆圧は、QUIC の場合と共通の送信スケジューラ (§4.1) で決める。ngtcp2 も SMX1 も、どの stream を書くかをアプリケーションが決める作りなので、同じスケジューラを使える。
- WebRTC の DataChannel (SCTP の stream) には、半閉鎖が無く、RESET と STOP_SENDING を区別できず、単方向 stream も無い。そのため peer-wire の stream を DataChannel に 1 対 1 で写すことはせず、信頼・順序付きの DataChannel 1 本の上で SMX1 を流す。DataChannel のメッセージは 256 KiB 以下に分割する (ブラウザとの相互運用の上限)。
- frame の種類は 10 個に収まり、fuzz の対象として小さい。
- B と C は優先度・上限・GOAWAY の意味を自分で決められない。E は D-T21 (LAN の大量転送は kernel TCP) と食い違う。

負けた案の残存リスク: D は自前のプロトコルなので、仕様の誤りを相互運用試験で見つけられない。frame の golden vector と、QUIC との意味の一致を確かめる試験 (AT-SY-TP-15) で補う。

### 3.2 D-X02 carrier ごとのセッション束縛

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. 全 carrier で外側 TLS の mTLS (HLO2 の証明書をそのまま使う) | 4 | 4 | 3 (TLS を終端する proxy や CDN、ブラウザ、WebRTC の DTLS では成り立たない) | 3 |
| B. 全 carrier で exporter に束縛した署名 SESS (security D-03 の案 A) | 4 | 4 | 3 (外側 TLS が途中で終端されると exporter が一致せず、接続できなくなる。ブラウザの JS からは exporter を取れない) | 3 |
| **C. carrier ごとに束縛方式を割り当てる。QUIC / TCP+TLS は外側の mTLS。native の WSS / WebTransport は外側 TLS の内側で TLS 1.3 mTLS をもう一度張る。WebRTC は DTLS fingerprint の署名と nonce。web は server nonce・JS が知っている接続先のホスト名とポート・Origin への署名。同一機内の peer 転送は OS 資格と nonce 署名** | 3 | 3 | 5 | 5 |
| D. 全 carrier で Noise XX (Ed25519 から X25519 へ変換) | 3 | 2 | 4 (TLS とは別の第 2 の暗号路になる。HLO2 と二重管理になる) | 2 |

**採用: C (SPEC-SY-transport-session-profiles)。**

- native peer 同士では、どの carrier を通っても、最終的に HLO2 と同じ「SPKI を pin した TLS 1.3 mTLS + SESS」が端から端まで成り立つ。WebRTC だけは DTLS の上なので、fingerprint を署名で束縛する別の方式を使う。
- security D-03 は案 A (exporter 署名 Hello) を「クライアント証明書を運べない経路が現れた場合の代替」として残している。ブラウザの web 区分がその経路に当たる。ただしブラウザの JS は exporter も WSS の相手の証明書も取れないので、本書では server nonce・接続先のホスト名とポート・Origin への束縛に置き換え、その弱さの分だけ権限を絞る (§3.8)。WebTransport では、ブラウザ側で `serverCertificateHashes` を使ってサーバの証明書を固定できる。

### 3.3 D-X03 QUIC スタック

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| **A. ngtcp2 (+ nghttp3)。sans-IO で、暗号は OpenSSL 3.5 の QUIC API (`ngtcp2_crypto_ossl`)。MIT** | 3 | 3 | 5 (relay の WSS や DataChannel の上でも同じ QUIC 接続を回せる。Ed25519 の mTLS、GSO/GRO は自前の UDP 層で実装する) | 5 |
| B. msquic (MIT) | 4 | 4 | 3 (Windows 既定の Schannel は TLS で Ed25519 証明書を扱えないので、Windows でも OpenSSL 版でビルドすることになる。datapath を差し替えられず、relay の WSS の上の QUIC に使えない) | 3 |
| C. quiche (Cloudflare、BSD-2) | 3 | 2 | 4 (sans-IO だが Rust 製で、C++ のビルドに cargo と BoringSSL が入る) | 2 (Rust から離れる移行の目的と食い違う) |
| D. OpenSSL 3.5 の組込み QUIC だけを使う | 2 | 3 | 2 (server 側の成熟度、GSO と輻輳制御の差し替えに未知の点が多い) | 3 |

**採用: A。** 決め手は relay v2 の WSS 経路である。そこでは QUIC の datagram を UDP 以外で運ぶので、sans-IO のスタックが要る。msquic は性能で勝る場面があるので、A で TG-01 / TG-03 を満たせない場合の代替として TQ1 に残す。輻輳制御は ngtcp2 の cubic と bbr を接続ごとに選べるようにする (transfer D-T20)。

### 3.4 D-X04 TLS ライブラリ

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| **A. OpenSSL 3.5 系 LTS を全 OS で source からビルドし、URL + SHA-256 でピン留めする。ビルドは `SYNERGOS_DEPS_PREFIX` での事前ビルド (Apache-2.0)** | 5 | 3 | 5 (Ed25519 証明書、`SSL_export_keying_material`、Linux の kTLS、ngtcp2 との結合、FIPS provider を後から選べる) | 5 |
| B. BoringSSL | 3 | 3 | 4 (安定版と ABI 保証が無く、Google が一般利用を勧めていない) | 3 |
| C. OS の TLS (Schannel / Secure Transport / OpenSSL) | 3 | 2 | 2 (Ed25519 の mTLS と exporter の対応が OS ごとにばらつく) | 2 |
| D. wolfSSL | 3 | 3 | 4 | 2 (GPL か商用ライセンス) |

**採用: A。** 現行の `synergos-custody/native` は POSIX でシステムの OpenSSL 3 を `find_package` で使い、Windows では bcrypt を使っている。transport 層は全 OS でピン留めしたものを使う。custody 側を揃えるかどうかは TQ2 とする。Ed25519 の署名と検証は、既存の trust 層 (Monocypher) と TLS 層 (OpenSSL) の 2 か所に分かれる。golden vector で両者の一致を確かめる (AT-SY-TP-16)。

### 3.5 D-X05 WebRTC・WebSocket・WebTransport・mDNS の実装

| 対象 | 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|---|
| WebRTC | **A. libdatachannel (MPL-2.0。usrsctp (BSD)、libjuice (MPL-2.0)、OpenSSL backend)** | 4 | 4 | 5 | 5 |
| WebRTC | B. Google libwebrtc | 2 | 1 (ビルドが巨大で depot_tools が要る) | 5 | 2 |
| WebSocket | **A. 自前の RFC 6455 codec + llhttp (MIT) で HTTP/1.1 の upgrade を解析** | 4 | 3 | 5 (上限・逆圧・実行器を自分で決められる。fuzz の対象が小さい) | 5 |
| WebSocket | B. Boost.Beast (BSL) | 4 | 3 | 4 | 3 (Boost.Asio が実行器の選択を縛る。依存が大きい) |
| WebSocket | C. libdatachannel 内蔵の WebSocket | 4 | 4 | 3 (インターネットに向く relay で必要な上限の細かい制御が無い) | 3 |
| WebTransport | A. nghttp3 + 自前の WebTransport 層 (draft-ietf-webtrans-http3) | 2 | 2 | 4 | 4 |
| WebTransport | B. Google quiche (C++) | 2 | 1 | 4 | 2 |
| WebTransport | **C. XP5 まで作らない。ブラウザは WSS を使う** | 5 | 5 | 3 | 4 |
| mDNS | **A. 自前の最小実装 (問合せ 1 種と応答 1 種だけ。RFC 6762 の一部。DNS 解析は上限付き)** | 4 | 4 | 5 (§4.8 の目隠し beacon に必要な分だけを持つ) | 5 |
| mDNS | B. OS の API (Windows `DnsServiceRegister`、macOS `dns_sd`、Linux Avahi) | 3 | 2 (OS ごとに 3 実装。Linux では Avahi が無い環境がある) | 4 | 3 |
| mDNS | C. mjansson/mdns (Unlicense、単一ヘッダ) | 4 | 4 | 4 (解析の上限を足す改造が要る) | 4 |

**採用: WebRTC は A、WebSocket は A、WebTransport は C (TQ5 で再判断)、mDNS は A (C の解析部を参考にし、取り込まない)。** libdatachannel と libjuice の MPL-2.0 はファイル単位の copyleft である。本書の方針は「MPL のファイルは改変しない。配布物に MPL ソースの入手先を記載する」で、これを満たす限り静的リンクしてよい。受け入れは TQ12 で確認する。

### 3.6 D-X06 複数経路の同時利用

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. 1 本の stream を複数の carrier に分けて送る (multipath) | 1 | 1 | 4 | 2 (順序の回復、輻輳の結合、認可と失効の対象が経路ごとに増える) |
| **B. peer の組あたり primary の経路を 1 本にする。待機経路は probe だけ。切替は再認証し、範囲再開で続ける。並列化は複数の送信元で行う (TXF2 の swarm)** | 4 | 4 | 4 | 5 |
| C. B に加えて、同じ session に結び付けた TCP の bulk lane を TXF2 の DATA にだけ使う | 3 | 3 | 5 (LAN 10 GbE で QUIC の CPU 上限を回避できる) | 4 |

**採用: B。C は XP4 以降の選択肢として caps bit `bulk_lane_v1` だけを予約し、採否は TQ6 で計測後に判断する。** B でも LAN では TCP+TLS+SMX 自体が primary になれる (§4.4 の順位で LAN の TCP が QUIC より先に成功した場合) ので、D-T21 の目的は B でもおおむね達成できる。

### 3.7 D-X07 同時 dial の解決

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. 新しい方を残す (現行と HLO2 の現行文) | 5 | 5 | 1 (同時 dial では両側が相手の接続を「古い」とみなし、両方閉じる。R3) | 1 |
| B'. 確立から 5 秒以内に重なった場合だけ PeerId で決め、それ以外は PING で古い方の生存を確かめる (初版の案) | 4 | 4 | 2 (5 秒の窓を各端が自分の時計と到着順で独立に判定するので、窓の境界で両端の判断が割れる) | 2 |
| **B. 時間窓を置かず、同じ組の認証済みセッションが 2 本になったら、常に PeerId (32 B) の小さい側が dial した方を残す。古い方を捨てたいときは、捨てる側が明示の GOAWAY を一方向に送る。両端が合意した経路移行 (SESS の `migrate`) は対象外** | 4 | 4 | 5 | 5 |
| C. 先に dial した方を残す (時刻を比べる) | 3 | 4 | 2 (時計のずれで両端の判断が割れる) | 2 |

**採用: B (SPEC-SY-transport-session-dedup)。** 判定の入力は「2 つの PeerId」と「それぞれのセッションをどちらが dial したか」だけである。どちらも両端で同じ値になり、時計や到着順に依存しないので、通信なしで必ず同じ答えになる。HLO2 の「認証が済んでから閉じる」規則は残す。
- 生きている古いセッションを、相手が再起動後に張り直した新しいセッションで置き換えたい場合がある (相手の dial が負ける向きのとき)。その場合、古いセッションを持っていた側は、SESS の `boot_id16` (起動ごとの乱数) の違いで前の世代のセッションと判断し、GOAWAY を一方向に送って明示的に捨てる。GOAWAY を受けた側は、そのセッションを候補から外す。PING の応否のような、両端で観測が割れうる条件は判定に使わない。
- 経路の格上げは `migrate` で両端が合意した移行なので、dedup に閉じられない (§4.4)。

### 3.8 D-X08 ブラウザ参加者の扱い

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. ブラウザをデータ面に入れない。閲覧は edge / custody の HTTP 範囲取得 (SPEC-SY-object-get) と capability だけ | 5 | 5 | 3 | 4 |
| **B. A を既定にする。opt-in の `web` 区分を設け、読取専用・中継不可・保持不可で、Cernere が発行する web-session 会員証 (寿命 ≤15 分、WebCrypto の取り出せない Ed25519 鍵に束縛) を前提に、WSS / WebTransport / WebRTC で peer-wire の一部を使えるようにする** | 3 | 3 | 5 | 5 |
| C. ブラウザも通常のノードとして node card を持つ | 2 | 2 | 3 | 1 (ブラウザの記憶域に長寿命の node key が残る。名簿がタブの数だけ膨らむ) |

**採用: B (SPEC-SY-transport-web-peer)。** admin-ui はどの案でもデータ面に入らない。Cernere 側の依頼 (web-session の profile) は TQ4 で Cernere オーナーに諮る。依頼が通るまでは A だけで運用する。

### 3.9 D-X09 relay の下層

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. relay は UDP 443 の QUIC だけ | 5 | 5 | 2 (UDP が塞がれた網で中継できない) | 2 |
| **B. UDP 443 の QUIC と TCP 443 の WSS (proxy 越しは HTTP/1.1 CONNECT、要るときは HTTP/2 extended CONNECT)。中身は常に端から端までの QUIC (SPEC-SY-relay-v2 の現行どおり)** | 4 | 4 | 5 | 5 |
| C. B に加えて、TCP+TLS+SMX のセッションも relay に載せる (byte stream の中継) | 3 | 2 | 4 | 2 (relay の framing が 2 種類になり、内容を見ない性質の証明と上限の管理が二重になる) |

**採用: B。relay の契約は変えず、「relay 経路のセッションは常に QUIC で、それ以外の carrier は relay に載せない」という明確化だけを [変更提案] P2 として出す。**

### 3.10 D-X10 LAN 発見の公開範囲

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. 現行文どおり `{peer_id, card_hash}` を平文で流す | 5 | 5 | 2 | 2 |
| **B. 拠点の beacon 鍵による目隠し。instance 名を `HMAC-SHA256(site_beacon_key, "sy-beacon" ‖ epoch ‖ node_nonce16)` の先頭 16 B にする。TXT には `v=1`、beacon 鍵の `kid`、epoch ごとに新しい `node_nonce16` だけを入れる。鍵を持つ拠点のメンバーだけが照合できる。照合で得られるのは候補アドレスだけで、相手の身元は dial 後の mTLS で得た PeerId を directory の名簿と照合して決める。Windows の Public 網と site_map の cidr 外では送らない** | 4 | 4 | 4 (record の内容に固定識別子は無いが、送信元 IP と MAC は残る) | 5 |
| C. mDNS を使わない (directory だけ) | 5 | 5 | 3 (control が届かない間、同一拠点の直結が見つからない) | 3 |

**採用: B (SPEC-SY-transport-lan-discovery)。** SPEC-SY-directory の beacon の現行文を置き換える必要があるので、[変更提案] P3 とする。

### 3.11 既存契約・決定への変更提案の一覧

規範文は既存の正本 (security / transfer) が持ち続ける。以下は、統合時にその正本へ適用してほしい差分である。本書は既存の ID を再定義しない。

| # | 対象 (正本) | 現行の文言 | 提案する変更 | 理由 |
|---|---|---|---|---|
| P1 | SPEC-SY-hlo2-session-binding (security §4.2) | "QUIC with TLS 1.3 mutual authentication." / "On a duplicate PeerId, the old connection closes with `0x5302 superseded` only after the new one authenticates." | **置換**。(1) 先頭を "QUIC, or another carrier profile of SPEC-SY-transport-session-profiles, with TLS 1.3 mutual authentication end to end." に改める。(2) 重複の規則 (新しい方が勝つ) を削り、"When two authenticated sessions exist for the same PeerId pair, SPEC-SY-transport-session-dedup decides which one survives; a session agreed as a migration (`migrate` in SESS) replaces its predecessor only as defined in SPEC-SY-transport-path-selection." に置き換える | TCP+TLS と native の WSS でも同じ mTLS を使うため (§4.3)。「新しい方が勝つ」は同時 dial で両端の判断が割れる (R3) ので、追加ではなく置換になる (§4.5) |
| P2 | SPEC-SY-relay-v2 (transfer §4.12) | "fallback WSS on TCP 443 (HTTP/2 CONNECT where a proxy requires it)" | 末尾に "A relayed session is always end-to-end QUIC; byte-stream carriers (SPEC-SY-transport-smx) are never relayed. Before a join completes the relay accepts one message of at most 4 KiB; relayed frames are at most 2 KiB." を足す | §3.9。R4 の上限を契約の値として固定する (M21 の行の値の下限になる) |
| P3 | SPEC-SY-directory (transfer §4.10) | "fall back to an mDNS beacon `{peer_id, card_hash}` on the same site" | "fall back to the blinded mDNS beacon of SPEC-SY-transport-lan-discovery on the same site" に置き換える。directory の応答に `site_beacon_key{kid, key, exp}` を足す (同じ `site_id` のメンバーの membership LCT を持つ要求者にだけ返す)。control 側の実装は全体構成文書の S3 (control) で入れる | TP-GAP-04、§4.8。mDNS (S4) の前提を S3 で満たす |
| P4 | SPEC-SY-peer-wire (transfer §4.6) | "`caps: u64` = {txf2, range_plan_v1, heads_v1, relay_v1, roles_v1, chunk_have_v1}" | caps に `smx_v1`、`carrier_wss_v1`、`carrier_webrtc_v1`、`carrier_wt_v1`、`web_peer_v1`、`bulk_lane_v1` (予約)、`local_shm_v1` を足す。ALPN `synergos/2` は TCP+TLS と内側 TLS でも同じ値にする。**注記**: SESS の能力の欄は、HLO2 (security §4.2) では `features[]`、peer-wire では `caps: u64` と名前と型が食い違っている。統合時にどちらかに揃えてほしい (本書は peer-wire の `caps` を使う) | 後から carrier を足すときに 2 回目の flag day を作らないため (§5.2) |
| P5 | SPEC-SY-node-roles (transfer §4.10) | "`candidates[{type: host \| srflx \| mapped \| relay, addr, prio, exp}]`" | `candidates[{type, carrier: quic \| tcp-tls \| wss \| wt \| webrtc, addr, prio, exp}]` にする。`carrier` を省略したら `quic` とみなす。`topo` に `listen_carriers[]` (card で承認された、外部から受ける carrier の一覧) を足す | 経路選択 (§4.4) が、どの carrier で候補を試すかを知るため。外部に listener を開くのは Cernere が承認した役割だけにするため |
| P6 | transfer M11 (実装要件) | "同一拠点の LAN host 候補 → IPv6 → IPv4 → server-reflexive + `CALL_ME_MAYBE` の同時 open → relay" (予算 3 秒) | §4.4 の段階表に置き換える (予算 3 秒は同じ) | carrier の追加 |
| P7 | SPEC-SY-signed-envelope の ctx 登録簿 (security §4.1) | (閉じた ctx の一覧) | ctx `transport-bind`、`rtc-offer`、`rtc-answer`、`web-sess` を足す。署名者はノード鍵 (`web-sess` だけは web-session 会員証の `sub_peer_id` の鍵) | §4.3、§4.6、§4.10 |
| P9 | SPEC-SY-hlo2-session-binding の SESS の形 (security §4.2) | "`SESS{v, membership_lct, client_version, features}`" | 欄を 4 つ足す: `bind` (任意。束縛方式が `dtls_fp_sig`・`os_cred_sig` のときの署名。§4.3、§4.9)、`migrate: prev_session_id` (任意。両端が合意した経路の移行。§4.4)、`resume: prev_session_id` (任意。経路を失った後の再確立のヒント。§4.4)、`boot_id16` (必須。プロセスの起動ごとの乱数。§4.5)。SESS_OK に `migrated: bool` を足す。どれも資格ではなく、完全な認証の後でだけ意味を持つ | carrier の追加、H3 (格上げが dedup に閉じられる) の解消 |
| P10 | SPEC-SY-node-roles の `topo` (transfer §4.10) | (`topo` に origin の欄は無い) | `topo.web{allowed_origins[], host_names[]}` を足す。`web_peer_v1` を有効にする edge / seed だけが持ち、Cernere の card 再発行で承認する | web peer の Origin とホスト名の照合 (§4.10) の根拠を Cernere 署名の card に置くため |
| P8 | transfer M08 と security M21 の上限 | `receive_window` = min(streams × 16 MiB, 256 MiB) と、`limits.peer_memory_bytes` 64 MiB | 接続の受信窓を peer のメモリ予算から制御用の予約を引いた値で clamp すると明記する。`max_pending_handshakes` は全 carrier 共通の 1 つの値にする (値は TQ8) | TP-GAP-07 |

## 4. 再設計の内容

### 4.0 読み方

- 機構 ID は TRANSPORT-Mxx、判断 ID は D-Xxx、ゴールは XG-xx、試験は AT-SY-TP-xx、未決事項は TQn。区分は security と同じで、C は互換契約の変更、I はネイティブ実装要件、O は運用。
- 実装はすべて C++ に置く。配置は `synergos-net/native/transport/` (抽象・SMX1・TCP・WSS・WebRTC・mDNS・経路選択)、`synergos-net/native/quic/` (ngtcp2 の結合と HLO2。security M02 の置き場所)、`synergos-relay/native/` (relay v2。security M06 と transfer M12)、`synergos-ipc/native/` (同一機内の peer 転送。既存の `local_stream` の隣) とする。どれも network-transport ドメインである。最終的な配置は `redesign-cpp-architecture.md` に合わせる。
- 「段」と「試行」: 経路選択 (§4.4) の「段」は、開始時刻を共有する試行の組である。「試行」は 1 つの (carrier, 宛先アドレス) への 1 回の接続の試みである。1 つの段が複数の試行を含む (例: QUIC の段は IPv6 と IPv4)。

### 4.1 TRANSPORT-M01 Transport / Connection / Stream の抽象

- 区分: C (SPEC-SY-transport-stream-semantics) + I。対象: TP-GAP-02。フェーズ XP1a。
- 目的: 上位層が carrier を知らずに済むようにし、carrier ごとの差を 1 か所に閉じ込める。

- 契約 SPEC-SY-transport-stream-semantics (正本: 本書)

  > Every carrier exposes the same stream semantics to peer-wire: bidirectional and unidirectional streams, ordered reliable bytes per stream, independent half-close (FIN) per direction, RESET with an application error code (abort send), STOP_SENDING with a code (abort receive), and no ordering guarantee across streams. Stream IDs are never reused within a connection. Each stream has a priority class `control > interactive > background > prefetch` plus an `incremental` flag; one scheduler per connection picks the next stream to send with strict precedence for `control` and weighted round robin with aging below it, so control streams never starve behind data. Writes are bounded: a stream's send buffer never exceeds its configured cap, and a write that would exceed it waits (backpressure) instead of allocating. A carrier that cannot provide one of these semantics must not be offered under `synergos/2`. Upper layers must not branch on the carrier except to read `PathInfo` for scheduling and display.

- インタフェース案 (C++20)。型と規約は全体構成文書 (`redesign-cpp-architecture.md` §3、SPEC-SY-arch-structured-concurrency) に合わせる。
  - 非同期の戻り値は `synergos::exec::task<T>`、エラーは `synergos::result<T>`。
  - バッファは所有型の `synergos::byte_buffer` / `buffer_chain` で渡す。span で借用したまま `co_await` をまたがない。
  - 起動は `task_scope::spawn` だけで行う。listen は `acceptor.serve(scope, handler, limits)` の形にし、コールバックで fire-and-forget にしない。
  - 外部を待つ操作はすべて締切 (`synergos::exec::deadline`、単調時計) を取る。

```cpp
namespace synergos::transport {
using synergos::byte_buffer;      // 所有型 (synergos_base)
using synergos::buffer_chain;
using synergos::result;
using synergos::exec::task;
using synergos::exec::task_scope;
using synergos::exec::deadline;

enum class Carrier : std::uint8_t { quic, tcp_tls, wss, webtransport, webrtc, local };
enum class Priority : std::uint8_t { control, interactive, background, prefetch };
enum class Binding : std::uint8_t { mtls_outer, mtls_inner, dtls_fp_sig, web_challenge, os_cred_sig };

struct AppError { std::uint32_t code; };          // 0x53xx (security Q-SY-1 と一緒に確定)
struct PathInfo {
  Carrier carrier; Endpoint local, remote;
  bool lan, relayed; std::uint32_t rtt_us, mtu, est_bps;
};

class Stream {
 public:
  virtual ~Stream() = default;
  virtual std::uint64_t id() const noexcept = 0;
  // 受信: 最大 max_bytes を所有バッファで返す。空の chain = FIN 受信
  virtual task<result<buffer_chain>> read(std::size_t max_bytes, deadline) = 0;
  // 送信: バッファの所有を移す。送信バッファの上限で待つ (逆圧)
  virtual task<result<void>> write(byte_buffer data, deadline) = 0;
  virtual task<result<void>> write(buffer_chain data, deadline) = 0;
  virtual void finish() noexcept = 0;                 // 送信側の半閉鎖 (FIN)
  virtual void reset(AppError) noexcept = 0;          // 送信の中止
  virtual void stop_sending(AppError) noexcept = 0;   // 受信の中止
  virtual void set_priority(Priority, bool incremental) noexcept = 0;
  virtual std::size_t send_buffer_available() const noexcept = 0;
};

class Connection {                                   // carrier 1 本 = 経路 1 本
 public:
  virtual ~Connection() = default;
  virtual const PathInfo& path() const noexcept = 0;
  virtual Binding binding() const noexcept = 0;
  virtual std::span<const std::byte, 32> peer_id() const noexcept = 0;  // 束縛から導いた値だけ
  virtual task<result<std::unique_ptr<Stream>>> open(bool bidi, Priority, deadline) = 0;
  virtual task<result<std::unique_ptr<Stream>>> accept(deadline) = 0;
  virtual void close(AppError, std::string_view reason) noexcept = 0;
  virtual result<std::array<std::byte, 32>> exporter(std::string_view label) const = 0; // 束縛の検査用
};

class Incoming {                                     // 認証前の 1 接続。所有型
 public:
  virtual ~Incoming() = default;
  virtual Carrier carrier() const noexcept = 0;
  virtual const Endpoint& remote() const noexcept = 0;
  virtual task<result<std::unique_ptr<Connection>>> handshake(deadline) = 0;
  virtual void refuse(AppError) noexcept = 0;
};

struct AcceptLimits {                                // SPEC-SY-transport-limits
  std::size_t max_pending_handshakes;                // carrier 共通のセマフォを共有する
  std::chrono::milliseconds auth_deadline;
  TokenBucketSpec per_source;
};

// handler は acceptor が scope に spawn したタスクの中で呼ばれる。
// acceptor の受付ループ自体は handshake を待たない。
using IncomingHandler = std::function<task<void>(std::unique_ptr<Incoming>)>;

class Acceptor {                                     // carrier ごとの受付。全体構成文書の acceptor 規約に従う
 public:
  virtual ~Acceptor() = default;
  // scope が close されるまで受け付け、接続ごとに scope.spawn(handler(...)) する
  virtual task<result<void>> serve(task_scope& scope, IncomingHandler handler, const AcceptLimits&) = 0;
};

class Transport {                                    // carrier ごとに 1 実装
 public:
  virtual ~Transport() = default;
  virtual Carrier carrier() const noexcept = 0;
  virtual task<result<std::unique_ptr<Connection>>> dial(const DialTarget&, deadline) = 0;
  virtual result<std::unique_ptr<Acceptor>> bind(const ListenSpec&) = 0;
};

class PeerSession {                                  // 認証・SESS・CapSet を持つ論理セッション
 public:
  std::span<const std::byte, 32> peer_id() const noexcept;
  std::uint64_t session_id() const noexcept;
  const CapSet& caps() const noexcept;               // security M03
  Connection& primary();                             // 経路は差し替わる (§4.4)
  task<result<std::unique_ptr<Stream>>> open(StreamKind, Priority, deadline);
};
}
```

- 不変条件:
  - `Connection::peer_id()` は、束縛 (§4.3) から導いた値しか返さない。自己申告の値は入らない。
  - `PeerSession` は SESS_OK を受けるまで stream を上位に渡さない (security M02「認証前の接続は stream を開けない」)。
  - `Acceptor::serve` の受付ループは、OS の接続を受けて `scope.spawn` するだけで、handshake を `co_await` しない (§4.7)。接続ごとの task は接続 scope に属し、daemon の停止で必ず止まる。
  - `read` と `write` は所有型のバッファでやり取りするので、呼び出し側のバッファの寿命が `co_await` をまたいで問題になることはない。
- 送信スケジューラ: QUIC (ngtcp2 は書く stream をアプリケーションが選ぶ)、SMX1、WebTransport は同じスケジューラの実装を共有する。WebRTC と同一機内の peer 転送は SMX1 の上なので、同じスケジューラがそのまま使える。
- 失敗時: 未対応の意味を求められた carrier は、成功を返さずに `0x5304 unsupported_version` 相当で拒否する (`cpp-migration.md`「No native layer may report success for an unsupported operation」)。

### 4.2 TRANSPORT-M02 TCP + TLS 1.3 と SMX1

- 区分: C (SPEC-SY-transport-smx) + I。対象: TP-GAP-01。フェーズ XP1a (TCP+TLS と SMX1 の部品は S3 の HTTP の前に入る。peer 間で使うのは S4 の flag day から)。
- 目的: UDP が使えない網と、LAN の大量転送 (D-T21) に、kernel TCP の経路を用意する。

- 契約 SPEC-SY-transport-smx (正本: 本書)

  > SMX1 multiplexes SPEC-SY-transport-stream-semantics over one reliable ordered byte stream that is already authenticated by SPEC-SY-transport-session-profiles (TCP+TLS 1.3 mTLS, the inner TLS of a native WSS carrier, one reliable ordered WebRTC DataChannel whose messages are at most 256 KiB, or the control channel of the same-machine peer carrier). Each frame is a 12-byte header `type u8 | flags u8 | rsv u16 (zero) | stream_id u32 | length u32` followed by `length` bytes. Types: SETTINGS, OPEN, DATA, WINDOW, RESET, STOP_SENDING, PRIORITY, PING, GOAWAY, CLOSE; flags carry FIN on OPEN/DATA and ACK on PING/SETTINGS. The dialer uses odd stream IDs and the listener even ones; bit 1 marks unidirectional streams; IDs increase strictly and are never reused. The first frame from each side is SETTINGS `{max_streams_bidi, max_streams_uni, initial_stream_window, connection_window, max_frame_payload}`; nothing else is accepted before it, and SETTINGS is never renegotiated upward. `max_frame_payload` is at most 256 KiB; a frame whose length exceeds the negotiated maximum, a nonzero `rsv`, an unknown type, DATA beyond the advertised credit, or an OPEN beyond `max_streams_*` closes the connection with a protocol error before any allocation for that frame. Flow control is credit based per stream and per connection with WINDOW increments; the connection window is clamped to the peer memory budget of SPEC-SY-transport-limits. GOAWAY carries the last processed stream ID; streams above it may be retried on another path. PING is answered within the idle timeout or the connection is considered dead. ALPN on the carrying TLS is `synergos/2`; SESS of SPEC-SY-hlo2-session-binding is the first bidirectional stream exactly as on QUIC.

- 仕組み:
  - TCP: `TCP_NODELAY` を有効にする。Linux で使えるときは kTLS (OpenSSL の `SSL_OP_ENABLE_KTLS`) を使い、TXF2 の DATA の本体を object store から `sendfile` で送る (transfer M02 の「読込 1 回」を崩さない)。Windows と macOS では普通の TLS write にする。
  - 窓: stream の初期窓は transfer M08 の `stream_receive_window` (16 MiB) を使い、接続の窓は §4.7 の peer 予算で clamp する。
  - 輻輳: kernel に任せる (Linux は `TCP_CONGESTION` で bbr か cubic を選べる。既定は OS のまま。transfer D-T20 と同じく、計測してから決める)。
  - ポート: 既定は QUIC と同じ番号を TCP でも受ける (`listen_carriers` に `tcp-tls` があるときだけ)。インターネット向けは TCP 443 で、WSS と同じポートを ALPN で振り分ける (`synergos/2` なら SMX1、`http/1.1` なら WSS)。
- 不変条件: SETTINGS より前、または SESS_OK より前に上位の stream を作らない。frame の長さを確かめる前に確保しない (SPEC-SY-decode-bounds)。
- 失敗時: protocol error は `0x5310 transport_protocol` (仮の値。TQ7) で閉じ、`peer.transport_error{carrier, reason}` を出す。
- 担保手段: frame の golden vector、fuzz target `transport.smx` (`fuzz/registry.json` に登録)、QUIC と SMX1 で同じ stream 意味の試験を回す (AT-SY-TP-15)。

### 4.3 TRANSPORT-M03 carrier ごとのセッション束縛 (HLO2 の carrier 版)

- 区分: C (SPEC-SY-transport-session-profiles、SPEC-SY-transport-webrtc-binding) + [変更提案] P1 と P7。対象: R1、TP-GAP-01。フェーズ XP1〜XP4。

| carrier | 束縛方式 | 外側の層 | peer の識別の根拠 | 会員証の載せ方 | caps の交渉 | 再生への耐性 |
|---|---|---|---|---|---|---|
| QUIC | mtls_outer | QUIC の TLS 1.3 | 双方の Ed25519 SPKI の pin (HLO2) | SESS の membership LCT | SESS の `caps` | TLS の CertificateVerify が transcript を署名する |
| TCP+TLS | mtls_outer | TCP 上の TLS 1.3 | 同上 | 同上 | 同上 | 同上 |
| WSS (native) | mtls_inner | 外側 TLS (WebPKI か pin) → WebSocket → 内側 TLS 1.3 mTLS | 内側 TLS の SPKI の pin | 内側の SESS | 同上 | 内側 TLS の transcript。外側が proxy で終端されても成り立つ |
| WebTransport (native) | mtls_inner | HTTP/3 → WT の双方向 stream 0 → 内側 TLS 1.3 mTLS | 同上 | 同上 | 同上 | 同上 |
| WebRTC | dtls_fp_sig | DTLS (毎回新しく作る証明書) → DataChannel 1 本 → SMX1 | 両端の DTLS fingerprint と nonce への、ノード鍵の署名 | SMX1 の最初の双方向 stream の署名 SESS | 同上 | 毎回新しい fingerprint と、相手が選んだ nonce |
| web (ブラウザ) | web_challenge | ブラウザの TLS (WebPKI。WebTransport では `serverCertificateHashes` で固定してもよい) | server nonce・JS が知っている接続先のホスト名とポート・Origin への、web-session 鍵の署名 | web-session 会員証 | 固定の部分集合 (§4.10) | 1 回限りの server nonce (30 秒) |
| 同一機内の peer | os_cred_sig | 名前付きパイプ / UDS (別 node_id のノード同士) | OS の同一ユーザー検証と、nonce へのノード鍵の署名 | SESS | 同上 | server が選ぶ nonce |

- 契約 SPEC-SY-transport-session-profiles (正本: 本書)

  > A peer session on any carrier yields the same authenticated PeerId, the same Cernere-signed membership LCT check and the same SESS/SESS_OK exchange with `caps` as SPEC-SY-hlo2-session-binding, using exactly one binding profile per carrier. `mtls_outer` (QUIC, TCP+TLS): TLS 1.3 mutual authentication with self-signed Ed25519 certificates, PeerId derived from the pinned SPKI, ALPN `synergos/2`. `mtls_inner` (native WSS and WebTransport): the outer TLS only authenticates the endpoint or proxy and is never used for peer identity; a second TLS 1.3 handshake with the `mtls_outer` rules runs inside the carrier's first bidirectional byte stream, and SESS travels inside it. `dtls_fp_sig` is SPEC-SY-transport-webrtc-binding. `web_challenge` is SPEC-SY-transport-web-peer and grants only the `web` class. `os_cred_sig` is SPEC-SY-transport-local. No profile accepts a signed hello that is not bound to the current TLS transcript, the current DTLS fingerprints or a nonce chosen by the verifier in this connection; HLO1 and any bare signed hello are refused on every carrier. The `peer_id` caveat of the membership LCT must equal the PeerId of the binding, or the session closes with `0x5301 auth_mismatch`. 0-RTT and TLS session resumption tickets are never used to authenticate a state-changing session on any carrier. The authentication deadline (`auth_deadline_ms`, default 5000) covers the outer handshake, any inner handshake and SESS together.

- 契約 SPEC-SY-transport-webrtc-binding (正本: 本書)

  > Native peers use WebRTC only after signaling over an already authenticated channel (an existing peer session or a SPEC-SY-relay-auth room). Each side generates a fresh DTLS certificate per attempt. The offer is `Sig(rtc-offer, {from_peer, to_peer, offer_nonce16, dtls_fp_sha256, ice_ufrag, sdp_hash, iat, exp ≤ iat+60 s})` and the answer is `Sig(rtc-answer, {from_peer, to_peer, offer_nonce16, answer_nonce16, dtls_fp_sha256, ice_ufrag, sdp_hash, iat, exp ≤ iat+60 s})`, both by the node key named in a valid Cernere-signed node card. Each side rejects an offer or answer whose signer is not the expected `to_peer`/`from_peer`, whose nonce was already seen, or that has expired, and aborts the DTLS handshake if the remote certificate fingerprint differs from the signed one. After DTLS completes, exactly one reliable ordered DataChannel with negotiated ID 0 is opened and treated as a byte stream carrying SPEC-SY-transport-smx; each DataChannel message is at most 256 KiB, and SMX1 frames may span messages. Peer-wire streams are SMX1 streams, never separate DataChannels, so half-close, RESET, STOP_SENDING and unidirectional streams keep their meaning. The first bidirectional SMX1 stream carries `SESS{..., bind = Sig(transport-bind, offer_nonce16 ‖ answer_nonce16 ‖ fp_dialer ‖ fp_listener ‖ session_role)}` in each direction, then the normal membership check applies.

- 仕組み:
  - TLS の設定は全 carrier で共通にする。TLS 1.3 のみ、署名は `ed25519`、検証は SPKI の pin だけで行い、有効期間・中間証明書・server_name は判断に使わない (security M02 と同じ)。session ticket は発行しない。
  - native の WSS の外側 TLS は、OS の信頼ストアに、設定した追加の CA bundle を足して検証する (`content-http.md` の `--ca-bundle` と同じ考え方で、信頼の起点を受信した計画から取らない)。TLS を終端する proxy を通っても、内側の mTLS が端から端までの真正性を保つ。外側の検証に失敗したら接続しない。外側を「検証なし」にする設定は作らない。
  - WebRTC のシグナリングは relay v2 の signal frame (`CALL_ME_MAYBE` と同じ枠) か、既存のセッションの制御 stream で運ぶ。control はシグナリングを中継しない (control をデータ面の経路にしない)。
  - ctx `transport-bind`、`rtc-offer`、`rtc-answer`、`web-sess` は SPEC-SY-signed-envelope の閉じた登録簿に足す ([変更提案] P7)。
- 不変条件: どの carrier でも、PeerId は束縛方式から導いた値だけである。外側 TLS だけで認証された接続は、内側の mTLS が終わるまで SESS を受けない。
- 失敗時: 束縛の失敗は `0x5311 binding_failed` (仮の値。TQ7) と `peer.handshake_rejected{carrier, binding, reason}`。WebRTC の fingerprint の不一致は DTLS の alert で中止し、同じ peer への WebRTC の試行を 10 分止める。
- 担保手段: AT-SY-TP-04 (QUIC / TCP / WSS で Hello と SESS を再生する)、AT-SY-TP-05 (`tls-inspect` の下で native の WSS が成立し、内側の証明書を差し替えると失敗する)、AT-SY-TP-06 (WebRTC の offer の再生、fingerprint の差し替え、他人宛ての answer)、fuzz target `transport.rtc_signal`。

### 4.4 TRANSPORT-M04 経路選択 (happy-eyeballs の carrier 方向への拡張) と切替

- 区分: C (SPEC-SY-transport-path-selection) + I。[変更提案] P5、P6、P9。対象: TP-GAP-01、XG-01、XG-07。フェーズ XP1b〜XP4。
- 用語: 「段」は開始時刻を共有する試行の組、「試行」は 1 つの (carrier, 宛先アドレス) への 1 回の接続の試み (§4.0)。上限は段ごとの試行数と、1 回の dial 全体の試行数の両方で数える。

| 段 | 開始時刻 (dial の開始から) | 試す経路 | 段内の試行の上限 | 条件 |
|---|---|---|---|---|
| 0 | 0 ms | 前回成功した経路 (peer ごとの path memory。24 時間有効) | 1 | 記憶があり、網が変わっていない |
| 1 | 0 ms | LAN 直結: 同じ `site_id` の host 候補に、QUIC と TCP+TLS を並べて試す | 4 (アドレス 2 × carrier 2) | site_map の cidr に自分のアドレスがある、または目隠し beacon で見つかった |
| 2 | 0 / 250 ms | QUIC: IPv6 → IPv4 (RFC 8305 と同じく 250 ms ずらす)。server-reflexive と `CALL_ME_MAYBE` の同時 open | 3 (IPv6、IPv4、srflx) | candidates に `quic` がある |
| 3 | 400 ms | TCP+TLS+SMX: 相手の `tcp-tls` 候補 (IPv6 → IPv4) | 2 | candidates に `tcp-tls` がある |
| 4 | 800 ms | native の WSS: 相手の `wss` 候補 (proxy を設定していれば CONNECT 経由) | 1 | candidates に `wss` がある |
| 5 | 1200 ms | WebRTC: 既存の relay room でシグナリングする | 1 | 両端の caps に `carrier_webrtc_v1` があり、TQ3 で有効 |
| 6 | 1500 ms | relay v2: home relay の QUIC (UDP 443) → 失敗したら同じ relay の WSS (TCP 443) | 2 (順に 1 本ずつ) | directory に relay がある |

段内の上限を合計すると 14 になる。1 回の dial の試行は全体で **16 本以下**、同時に走る試行は **8 本以下** とする (段 0〜2 が重なる最初の 250 ms でも、1+4+3 = 8 に収まる)。

- 契約 SPEC-SY-transport-path-selection (正本: 本書)

  > A stage is a group of attempts sharing a start offset; an attempt is one connection try to one (carrier, destination address). Dialing a peer races the stages of this section within a 3 s budget and keeps the first attempt that completes authentication and SESS_OK; losing attempts are cancelled and closed without side effects and are never registered as sessions. Each stage is limited to its listed number of attempts, one dial makes at most 16 attempts in total with at most 8 running at once, and at most `dial.max_outstanding` (default 64) dials run per process; every destination passes the SPEC-CU-egress-policy classifier before any packet is sent. Only measured candidates from a valid node-signed Presence, declared endpoints of a Cernere-signed card, the directory's relays and same-site beacons are dialed; nothing is guessed. A peer pair keeps one primary path; other carriers may be probed but carry no streams. A path upgrade (for example relay to direct, or WSS to QUIC) is attempted on network change, 10 s after a lower-tier success, and every 10 min, and only by the peer that dialed the current session. The upgrade completes a full new authentication on the new path and sends `SESS{migrate: prev_session_id}`; the listener accepts it as a migration only if the new session presents the same PeerId as the previous one and a membership LCT re-verified against the current Cernere keys, RosterStatus and revocation bundle, and answers `SESS_OK{migrated: true}`. An agreed migration replaces the previous session for both sides and is exempt from SPEC-SY-transport-session-dedup; new streams move to it and in-flight streams on the previous path finish within 5 s or resume. A `migrate` naming an unknown or foreign session is treated as an ordinary new session. On losing the primary path, the session is re-established on the next working stage within 10 s; `SESS{resume: prev_session_id}` is only a hint that lets both sides reattach pending TXF2 `req_id`s and the SYNC stream after full authentication, never a credential. A resumed session must present the same PeerId and a membership LCT that is still valid against the current revocation bundle. Displayed path state reflects the authenticated carrier actually in use.

- 仕組み:
  - QUIC の connection migration は、同じ carrier の中でアドレスが変わったとき (Wi-Fi から有線、NAT の再束縛) に使う。carrier をまたぐ移動は、上の再確立で行う。
  - 切替の費用: TXF2 の部分状態は `.part` と 16 KiB group の bitmap (transfer M07) なので、切替で失うのは未確認の範囲だけである。SYNC は新しい経路で HAVESET を 1 回交換して追い付く (transfer M09)。
  - relay の下層: relay v2 は QUIC (UDP 443) を先に試し、だめなら同じ relay の WSS (TCP 443) を使う。どちらでも中身は ngtcp2 の QUIC で、HLO2 が端から端まで成り立つ。TCP+TLS+SMX と WebRTC は relay に載せない ([変更提案] P2)。
  - proxy: OS の proxy 設定 (Windows は WinHTTP の自動 proxy と PAC、macOS は CFNetwork、Linux は `HTTPS_PROXY` と `NO_PROXY`) を使い、WSS と relay の WSS にだけ適用する。proxy の認証情報は OS の資格情報ストアから取り、ログには出さない。
  - 状態表示: `NetworkSnapshot` (transfer M08) に `carrier`、`binding`、`relayed`、`lan` を足す。偽の成功 (transfer の「偽の `Ok(Relay)`」) は作らない。
- 不変条件: 経路の切替で認可が緩むことはない。CapSet は新しい経路の SESS の LCT から作り直す。
- 失敗時: 全段が失敗したら、wanted-set に残して次の照合で再試行する (transfer M07)。dial の失敗は指数 backoff (上限 5 分、full jitter)。
- 担保手段: AT-SY-TP-01 (`udp-blocked`)、AT-SY-TP-10 (切替)、AT-SY-TP-17 (dial の並列上限と egress 分類器)。

### 4.5 TRANSPORT-M05 同時 dial と重複セッション

- 区分: C (SPEC-SY-transport-session-dedup) + [変更提案] P1 (置換)。対象: R3。フェーズ XP1b。

- 契約 SPEC-SY-transport-session-dedup (正本: 本書)

  > When two authenticated sessions exist between the same pair of PeerIds and neither is an agreed migration of the other (SPEC-SY-transport-path-selection), both sides keep the session dialed by the peer whose 32-byte PeerId is lexicographically smaller and close the other with `0x5302 superseded`, without any message exchange and without any time window, clock comparison or liveness probe. If both sessions were dialed by the same peer, the one with the larger `session_id` assigned by the listener in SESS_OK is kept. Every SESS carries `boot_id16`, fresh for each process start; sessions are compared by this rule only when both carry the same pair of `boot_id16` values. A session whose remote `boot_id16` differs from that of a newer authenticated session from the same PeerId belongs to a previous incarnation of that peer: the holder sends GOAWAY with `0x5302` on the stale session, a one-way notice that needs no answer, removes it and keeps the newer session. A peer that wants to abandon any session it holds does the same with GOAWAY; the receiver removes it from the registry, and only then can a new session take its place. Session replacement never happens before the replacing session has completed authentication and SESS_OK. Streams already open on the closed session may finish for up to 5 s or are reset with `0x5302`; TXF2 requests resume on the kept session. The connection registry is keyed by PeerId, holds at most one primary session per peer and is bounded (LRU with `limits.max_sessions`).

- 仕組み: 接続レジストリの操作は 1 つの関数 `resolve(existing, candidate) -> keep | replace | reject` にまとめ、単体試験で全ての組合せを網羅する。入力は両セッションの (dialer の PeerId、listener が振った `session_id`、相手の `boot_id16`、`migrate` の合意の有無) だけで、時刻や PING の結果は入れない。現行の `store_connection` のような無条件の上書きは無い。
- 再起動した相手: 相手が再起動して張り直したセッションが、PeerId の規則では負ける向き (相手の PeerId が大きく、こちらが dial した古いセッションが残る) になることがある。その古いセッションは、相手側では既に存在しない。そこで SESS に起動ごとの `boot_id16` を載せる (P9)。新しいセッションの相手の `boot_id16` が古いセッションと違えば、古い方は前の世代のものと分かるので、こちらは古い方に GOAWAY を一方向に送って捨て、新しい方を残す。相手側には新しいセッションしか無いので、両端の結論は一致する。`boot_id16` は mTLS の内側で運ぶので、PeerId の鍵を持たない者は偽れない。
- 担保手段: AT-SY-TP-09 (同時 dial を 1000 回。遅延・順序・時計のずれを乱数で変える)。

### 4.6 TRANSPORT-M06 WebSocket (WSS) と relay の WSS 下層

- 区分: I (+ [変更提案] P2)。対象: TP-GAP-01、R4。フェーズ XP3。
- 仕組み:
  - upgrade: llhttp で HTTP/1.1 を解析する。要求行とヘッダの合計は ≤8 KiB、ヘッダは ≤32 個で、超えたら 431 で閉じる。`Sec-WebSocket-Protocol` は `synergos.v2` (native)、`synergos.relay.v2` (relay)、`synergos.web.v2` (web) のどれかでなければ 400。拡張 (permessage-deflate) は受けない (transfer D-T18: 内容は圧縮済み。圧縮爆弾の面も消える)。
  - frame: binary だけを受ける (text は 1003 で閉じる)。分割 (continuation) は受けるが、組み立てた後のメッセージを含めて上限を守る。上限は native と web が 256 KiB + 64 B (SMX1 の 1 frame)、relay は join 前が 4 KiB、join 後が 2 KiB。超えたら 1009 で閉じる。client → server の mask を検査する。
  - native の WSS: WebSocket の binary メッセージの列を byte stream とみなし、その上で内側 TLS 1.3 mTLS → SMX1 を動かす。
  - relay の WSS: 1 メッセージ = relay v2 の frame 1 個 (`{dst_peer_id[32], datagram}`)。relay は逆圧がかかったら datagram を捨て、キューを溜めない (SPEC-SY-relay-v2)。
- 不変条件: 認証前の WebSocket 接続は、4 KiB を超える 1 通を受け取れない。relay は join が済むまで何も中継しない。
- 担保手段: fuzz target `transport.ws`、AT-SY-TP-18 (relay の 64 MiB メッセージ・認証なしの join・join 前の中継が、すべて拒否される)。

### 4.7 TRANSPORT-M07 上限と DoS 対策 (M21 との整合)

- 区分: C (SPEC-SY-transport-limits) + I。security M21 の Synergos 行の、transport 部分の下限を決める。[変更提案] P8。対象: R2、R4、TP-GAP-07、XG-05、XG-08。フェーズ XP1a から。

- 契約 SPEC-SY-transport-limits (正本: 本書)

  > Accept loops never await a handshake: an acceptor runs as `serve(scope, handler, limits)`, only takes the OS-level connection, applies a per-source-address token bucket and spawns the handler for that `Incoming` into the connection's `task_scope`, where each handshake runs as an independent task with a deadline under one process-wide pending-handshake semaphore shared by all carriers (`transport.max_pending_handshakes`); no callback is fired and forgotten. Above 50 % occupancy QUIC uses Retry address validation and TCP-based carriers refuse new connections from sources that already hold a pending handshake. Each pending connection is limited to 64 KiB of buffered input outside the TLS library state, and to `auth_deadline_ms` (default 5000) until SESS_OK; WebSocket upgrades to 8 KiB of headers and 2 s. After authentication every carrier enforces an idle timeout (default 60 s, with keepalive every 15 s), per-kind stream limits, a first-byte deadline and a frame deadline per stream, and the per-peer memory budget `limits.peer_memory_bytes` (default 64 MiB), which counts all buffers of all paths and sessions of that PeerId together; flow-control windows are clamped so the peer can never be owed more than its remaining budget. A peer exceeding its budget has its largest receive buffer reset with `0x5305 limited`; the process never stops serving other peers. Maximum frame or message sizes are: SMX1 256 KiB payload, WebSocket 256 KiB + 64 B (native/web), relay 4 KiB before join and 2 KiB after, WebRTC DataChannel messages 256 KiB, mDNS packets 1500 B, same-machine peer control frames 1 MiB. Every handler of every carrier, including relay join and frames, mDNS and the same-machine peer carrier, has a row in `abuse-policy.yaml`.

- 仕組み:
  - 構造: `Acceptor::serve(scope, handler, limits)` (carrier ごと) → `Incoming` → 保留セマフォ → `scope.spawn` した handshake task (task は独立していて、互いを待たない) → 束縛と SESS → 接続レジストリ (§4.5) → stream の振分け (security M03 の `may()` を本体より前に)。2026-12-11 レビューの R2 は、受付ループが handshake を待たない作りにすることで構造的に起こらなくなる。これは全体構成文書の SPEC-SY-arch-structured-concurrency (accept は受けて spawn するだけ) の transport 側の具体化である。
  - 送信元ごとの token bucket: 既定は 1 IP (IPv6 は /64) あたり 20 handshake/秒、burst 40。directory に載る peer の既知のアドレスは別の bucket にし、未知の送信元の洪水で既知の peer が締め出されないようにする。
  - 挙動点数: 束縛の失敗・protocol error・予算の超過を、peer (認証後) か送信元 (認証前) ごとに数え、閾値を超えたら 10 分間 accept で拒否して `peer.throttled` を出す (security M21)。
  - 窓とメモリ: 接続の受信窓 = min(transfer M08 の `receive_window`, `peer_memory_bytes` − 制御用の予約 1 MiB)。100 ms の RTT で 64 MiB あれば約 5 Gbps 分の BDP になり、TG-01 (≥800 Mbps) には足りる。
  - 値の一本化: `max_pending_handshakes` は全 carrier で 1 つの値にする。既定値は transfer Q18 と合わせて TQ8 で決める (64 か 256)。
- 不変条件: 1 つの接続の遅れ・停止・洪水が、別の接続の受付を 1 秒以上遅らせない (XG-05)。
- 担保手段: AT-SY-TP-08 (認証しない接続 64 本を混ぜた状態で 500 クライアントの受付)、AT-SY-TP-11 (メモリ上限)、AT-SY-SEC-17 (登録網羅)、AT-SY-SEC-23 (洪水)。

### 4.8 TRANSPORT-M08 LAN 発見 (mDNS / DNS-SD) と漏えい対策

- 区分: C (SPEC-SY-transport-lan-discovery) + [変更提案] P3。対象: TP-GAP-04、XG-09。フェーズ XP2 (全体構成文書の S4)。前提の `site_beacon_key` は directory の変更 (P3) として S3 (control) で入れる。

- 契約 SPEC-SY-transport-lan-discovery (正本: 本書)

  > The same-site beacon is DNS-SD service `_synergos._udp.local` whose instance label is the first 16 bytes (base32) of `HMAC-SHA256(site_beacon_key, "sy-beacon" ‖ epoch ‖ node_nonce16)`, where `epoch = floor(unix_time / 600)` and `node_nonce16` is fresh per epoch and carried in the TXT record together with `v=1` and the beacon key `kid`; no PeerId, card hash, host name, user name or OS name appears in any record, and the host name is a random label per epoch. The SRV/A/AAAA records carry only the QUIC/TCP port and addresses of the interface. `site_beacon_key` is delivered in the directory response only to holders of a valid membership LCT whose card has the same `site_id`, kept in memory only and rotated by `kid`. A receiver recomputes the label for each known site key; a match only yields a candidate address and proves nothing about identity, because the beacon names no peer. The receiver dials the candidate with full SPEC-SY-transport-session-profiles authentication, obtains the PeerId from the mTLS binding, and keeps the session only if that PeerId belongs to a node card listed in the directory's Cernere-signed ProjectRoster and that card's `site_id` equals the beacon's site; otherwise it closes the session and ignores the candidate for that epoch. Beacons are sent and answered only on interfaces whose address is inside the site's `site_map` CIDRs and, on Windows, never on networks of the Public category; at most one announcement per interface per 10 s and one answer per query per second; packets over 1500 bytes or with more than 16 records are dropped before parsing records.

- 仕組み:
  - 応答側は、鍵を持つ照合者にだけ意味のある名前を、拠点の cidr の中でだけ流す。カフェの Wi-Fi のように cidr が一致しない網では、何も送らない。
  - 受け手は beacon から相手の PeerId を知ることができない (beacon は誰の名前も含まない)。そのため「期待する PeerId を beacon から決めて dial する」ことはしない。dial した後に mTLS で得た PeerId を、directory の名簿 (Cernere 署名の ProjectRoster と card) と照合し、同じ `site_id` の card があれば残す。mDNS は候補アドレスを見つけるためだけに使い、認可の根拠にはしない。
  - 鍵を持つ攻撃者 (拠点の元メンバー) が偽の beacon で dial を誘っても、得られるのは mTLS の handshake 1 回分の試行で、名簿にない PeerId とはセッションにならない。dial は §4.4 の試行上限と egress 分類器を通る。
- 残存リスク:
  - 拠点の beacon 鍵を持つ元メンバーは、鍵がローテーションされるまで (directory の `exp` は最大 24 時間) beacon を照合できる。会員の失効時に `kid` を回す運用で縮める。
  - XG-09 が保証するのは DNS の record の内容だけである。mDNS の packet の送信元 IP アドレスと、同じ L2 上で見える MAC アドレスは固定識別子として残り、鍵を持たない観測者でもそれで同じ機器を追跡できる。OS の MAC アドレスのランダム化 (Wi-Fi の private address) に頼るしかなく、本書の範囲では消せない。cidr の外と Public 網で送らないことで、露出する網を拠点に限る。
- 担保手段: AT-SY-TP-12 (beacon の全 record を走査して固定識別子が無いことを確かめる。2 つの epoch の名前の相関の検定。Public 網で送信しない)。fuzz target `transport.mdns`。

### 4.9 TRANSPORT-M09 同一機内の peer 転送 (名前付きパイプ / UDS と共有メモリ)

- 区分: C (SPEC-SY-transport-local) + I。対象: TP-GAP-05、XG-10。フェーズ XP2 (全体構成文書の S4。HLO2 と会員資格ゲートを通すので S2 ではない)。
- 範囲: 同じ機械・同じ OS ユーザーで動く、**別 node_id** のノード同士の peer 転送 (例: デスクトップのノードと、同じ機械の AI エージェント用ノード)。1 node = 1 プロセスで、seed や chunk-store は同じプロセスの mode なので、同じ node_id 同士の接続は存在しない。この carrier は通常の PeerSession を作り、dedup (§4.5) の対象になる。CLI・GUI と daemon の間は、従来どおり SPEC-SY-ipc-capability の IPC で、本機構ではない。別の OS ユーザーのノード同士は、loopback の QUIC か TCP で、通常の HLO2 を使う。

- 契約 SPEC-SY-transport-local (正本: 本書)

  > The same-machine peer carrier connects only node processes of the same OS user on the same machine whose `node_id`s differ; a connection between two processes claiming the same `node_id` is refused. It yields an ordinary peer session: the remote PeerId must match a valid Cernere-signed node card, the session is subject to SPEC-SY-transport-session-dedup, and its CapSet comes from the membership LCT in SESS. The control channel is a Windows named pipe or an absolute-path Unix domain socket verified as in SPEC-SY-native-local-transport (token SID equality with identification-only impersonation level; SO_PEERCRED or getpeereid, and a socket file owned by the same user inside a 0700 runtime directory); the server additionally verifies the client the same way, and a mismatch or lookup failure denies. The listener first sends `nonce16`; the client answers `SESS{..., bind = Sig(transport-bind, nonce16 ‖ server_pid ‖ client_pid ‖ "local")}` with its own node key, the server answers with the same construction under its key, and each side derives the remote PeerId only from that signature and the matching node card. SMX1 runs over the control channel. Bulk data uses shared-memory rings created without a global name (an unnamed section duplicated into the verified peer process on Windows; memfd with seals passed by SCM_RIGHTS on Linux; an immediately unlinked random-name `shm_open` object passed by SCM_RIGHTS on macOS), one ring per direction, each at most `local.ring_bytes` (default 8 MiB). The receiver copies bytes out of the ring before verifying or using them, so later writes by the sender cannot change verified content. Frames on the control channel are at most 1 MiB under SPEC-SY-native-framing. No TCP, UDP or network-visible endpoint is created by this carrier.

- 仕組み: ring は単一生産者・単一消費者のリングバッファで、通知は制御チャネルの 1 バイトの doorbell (Windows は event、Linux は eventfd を併用してよい) で行う。stream の意味は、制御チャネルの上の SMX1 で表し、DATA の本体だけを ring に置く (SMX1 の DATA に `flags.ring` を立て、長さと ring 上の位置を送る)。
- 不変条件: 同一機内の peer 転送の SESS でも、CapSet は membership LCT から作る。同一ユーザーであっても、認可は省かない (security G5「同一 OS uid であることは管理権を意味しない」と同じ考え方)。同じ OS ユーザーの別ノードは互いの鍵ファイルを読める可能性があるが、それは OS の境界の問題で、本機構はそれ以上の権限を与えない。
- 担保手段: AT-SY-TP-13 (別ユーザーのプロセスからの接続を Windows / Linux / macOS で拒否する。送信側が ring を書き換えても、受信側の検証済み内容が変わらない)。OS ごとの実行時の検証は、各 OS で行う (`cpp-migration.md`「Windows execution cannot establish Linux/macOS runtime parity」)。

### 4.10 TRANSPORT-M10 ブラウザ参加者の権限境界

- 区分: C (SPEC-SY-transport-web-peer) + X (Cernere への依頼。TQ4) + [変更提案] P10 (card の `topo.web`)。対象: TP-GAP-06、XG-11。フェーズ XP4 (既定は無効)。

- 契約 SPEC-SY-transport-web-peer (正本: 本書)

  > admin-ui and any other browser UI use only the HTTP APIs of control or custody under their own authentication and never open a peer-wire session; the daemon exposes no localhost HTTP or WebSocket listener for browsers. An optional `web` peer class exists only on nodes whose Cernere-signed card has the `edge` or `seed` role and `web_peer_v1` enabled. A web peer connects over WSS or WebTransport with subprotocol `synergos.web.v2`; the server sends `{server_nonce16}` and the browser answers `{web_session_lct, target_host, target_port, Sig(web-sess, server_nonce16 ‖ target_host ‖ target_port ‖ origin ‖ iat)}`, where `target_host` and `target_port` are the host name and port the page's script itself used to open the connection, with a non-extractable WebCrypto Ed25519 key whose public key is the `sub_peer_id` of a Cernere-issued web-session membership token (`exp` ≤ 15 min, roles ≤ `read`, explicit projects, no `node_id`). The server checks the nonce once within 30 s, that `target_host` and `target_port` equal one of its own host names and the port it accepted the connection on (`topo.web.host_names` of its card), the `Origin` header and the signed `origin` against the card's `topo.web.allowed_origins`, and the token against Cernere keys and the revocation bundle. The binding relies on the browser's own TLS server authentication (WebPKI, or `serverCertificateHashes` pinning for WebTransport); no certificate value is taken from or checked against the page. A `web` session may open only TXF2 `WANT`/`WANT_MANY` and SYNC in receive-only mode for projects in both its token and the server's card scope; it is never asked to serve data, never answers HAVE, never relays, never publishes or forwards HEAD, never hosts JOIN1, never uses history or gossip, and has its own smaller memory budget (default 16 MiB). Over WebRTC, a web peer signals only through the edge or seed it is connected to, and the same restrictions apply.

- 仕組み:
  - ブラウザの JS は、TLS exporter も、WSS の相手の証明書も取得できない。そのため束縛は「JS が知っている接続先のホスト名とポート」・Origin・1 回限りの nonce への署名に依存し、サーバ側で自分のホスト名・受けたポート・card の許可 origin と照合する。サーバの真正性はブラウザ自身の TLS 検証 (WebPKI) に任せる。WebTransport では `serverCertificateHashes` でサーバの証明書を固定できるので、自己署名の証明書でも使える。
  - 別のサーバへの中継 (攻撃者のサーバが受けた署名を本物のサーバへ転送する) は、署名に入る `target_host` が攻撃者のホスト名になり、本物のサーバの照合で落ちる。nonce は本物のサーバが選んだ 1 回限りの値なので、再生もできない。
  - この束縛は mTLS より弱い (ブラウザが侵害されていれば、セッションを中から使われる) ので、その分を権限 (読取だけ、15 分) と予算で絞る。
  - admin-ui: control の HTTP (SPEC-SY-control-admin-auth) だけを使う。CSP の `connect-src` を control の origin に限り、peer-wire の endpoint を JS に渡さない。daemon は localhost に HTTP や WS を開かない (DNS rebinding と CSRF の面を作らない。Tauri は IPC を使う)。
  - Cernere への依頼 (案。規範文の正本は採否が決まってから security §4.34 に置く): web-session の profile `{iss:"cernere", ctx:"membership", kind:"web-session", sub_peer_id (WebCrypto 公開鍵), principal, org, projects[{project_ref, role:"read"}], exp ≤ now+900, jti}`。step-up は不要、発行のたびに監査を記録する。
- 担保手段: AT-SY-TP-14 (web セッションで禁止された全操作の試行が RESET される)、AT-SY-TP-07 (nonce の再利用、別の Origin、別のホスト名・ポートへの署名の転送)。

### 4.11 TRANSPORT-M11 依存ライブラリとピン留め

- 区分: I + O (security M29 の供給網ゲート)。フェーズ XP0。

| 用途 | 推奨 | ライセンス | Windows / Linux / macOS | 主な理由 | 次点 |
|---|---|---|---|---|---|
| QUIC | ngtcp2 | MIT | ○ / ○ / ○ (UDP 層と GSO/GRO は自前で、Windows は USO/URO を使う) | sans-IO で、relay の WSS と DataChannel の上でも使える (D-X03) | msquic (TQ1) |
| HTTP/3 (WebTransport) | nghttp3 | MIT | ○ / ○ / ○ | XP5 で WT を作る場合だけ | — |
| TLS / 暗号 | OpenSSL 3.5 系 LTS (source からビルド) | Apache-2.0 | ○ / ○ / ○ | Ed25519 mTLS、exporter、kTLS、ngtcp2_crypto_ossl (D-X04) | BoringSSL |
| WebRTC | libdatachannel (+ usrsctp, libjuice) | MPL-2.0 (usrsctp は BSD-3)。MPL のファイルは改変しない。配布物に MPL ソースの入手先を記載する | ○ / ○ / ○ | 小さく、OpenSSL backend を選べる (D-X05) | libwebrtc |
| HTTP/1.1 の解析 | llhttp | MIT | ○ / ○ / ○ | Node.js が使っている解析器で、fuzz の実績がある | 自前 |
| WebSocket | 自前の RFC 6455 codec | — | ○ / ○ / ○ | 上限と実行器を自分で持つため | Boost.Beast |
| mDNS | 自前の最小実装 | — | ○ / ○ / ○ | 目隠し beacon に必要な分だけ | mjansson/mdns |
| 既存 | Monocypher 4.0.2 (trust 層)、Lapilli::core の `lapilli::json` (nlohmann_json 3.11.3。L1 `synergos_codec`、SPEC-SY-json-codec) | CC0 or BSD-2 / LUDIARS 自前・MIT | 既存 | 変更しない | — |

- ピン留めの方針:
  - CMake で取り込める依存 (ngtcp2、nghttp3、libdatachannel、llhttp) は、既存の書き方 (`synergos-net/native/trust/CMakeLists.txt` の Monocypher。tarball に長いパスを含む Boost は `cmake/SynergosBoostJson.cmake` が展開を絞る) に合わせ、`FetchContent_Declare(<name> URL <release tarball or commit archive> URL_HASH SHA256=<hash> DOWNLOAD_EXTRACT_TIMESTAMP TRUE)` で固定する。git の tag 指定は使わない (tag は付け替えられる)。
  - OpenSSL は CMake のプロジェクトではなく、Perl の `Configure` でビルドする。Windows では NASM も要る (アセンブリの最適化)。そのため FetchContent でその場ビルドはせず、全体構成文書の `SYNERGOS_DEPS_PREFIX` (事前ビルド済みの依存を `find_package` で使う経路) での事前ビルドを必須にする。事前ビルドの手順は、source の URL + SHA-256 と同じ承認行から作る。
  - ビルド用の道具 (Strawberry Perl などの Perl、NASM) も `deps-approvals.json` の承認行に入れる (`{name, version, url, sha256, license, role: "build-tool"}`)。成果物には入らないが、供給網の一部として扱う。
  - XP0 で OpenSSL 単体のビルド時間とピークメモリを、Windows・Linux・macOS で計測して記録する (全体構成文書のビルドメモリの基準記録と同じ表に載せる)。
  - OpenSSL は `no-legacy no-weak-ssl-ciphers no-ssl3 no-tls1 no-tls1_1 no-dtls1` を基本にしてビルドする。WebRTC で DTLS 1.2 が要るので、`no-dtls1_2` は付けない。kTLS は Linux でだけ有効にする。
  - 版を上げるときは Revisor の PR で `deps-approvals.json` に `{name, version, url, sha256, license, reviewed_at, reviewer}` を足し、外部取込のレビュー待ち期間 (`content-http.md` の検証記録にある 7 日の上流履歴レビュー) を守る。SBOM は `spec/data/sbom-native.json` (新設) に出す。
  - ネットワークを使わずにビルドできるよう、`FETCHCONTENT_FULLY_DISCONNECTED` と、社内ミラーの URL (同じ hash) を併記できるようにする。

## 5. 実装ステップ・影響範囲・ロールバック方針

### 5.1 フェーズ表

フェーズ名は XP0〜XP5。全体構成文書の S0〜S8、security の P 系、transfer の T 系とは、下の「全体構成の段」と依存の列で結び付ける。変更はすべて Revisor の PR で取り込む (オーナー決定 2)。

| フェーズ | 全体構成の段 | 内容 | 対象 | 依存 | 検証 | ロールバック |
|---|---|---|---|---|---|---|
| **XP0** 契約・vector・依存の承認 | S0〜S1 | 本書の 10 契約と [変更提案] P1〜P10 を正本へ統合する。SMX1・WS・mDNS・RTC シグナリングの golden vector。`fuzz/registry.json` に transport の decoder を登録 (報告モード)。`deps-approvals.json` に依存とビルド用の道具 (Perl・NASM) を登録。OpenSSL 単体のビルド時間とピークメモリを 3 OS で計測。`SYNERGOS_DEPS_PREFIX` での OpenSSL の事前ビルド手順 | `spec/`、`spec/vectors/transport/`、`fuzz/`、依存の事前ビルド手順 | T0、security P0/P1、全体構成 S1 の `SYNERGOS_DEPS_PREFIX` | vector の自己試験、登録ゲート、OpenSSL の事前ビルドが 3 OS で通る | 文書の revert |
| **XP1a** transport 抽象と TCP+TLS | S3 の前 (S3 の HTTP が使う) | M01 (抽象・`Acceptor::serve`・送信スケジューラ)、TCP+TLS 1.3 (OpenSSL のピン留め版、Ed25519 の pin 検証、server 証明書の WebPKI 検証の両方)、SMX1 の codec、M07 のうち carrier 共通の受付パイプラインと上限。この段階では peer の会員資格を通さず、control・custody の HTTP (全体構成文書の `synergos_http`) の下層として使う | `synergos-net/native/transport/` | XP0、全体構成 S1 (`synergos_exec`、`byte_buffer`) | AT-SY-TP-08 と 11 (TCP 側)、AT-SY-TP-15 (SMX 単体)、AT-SY-TP-16 | S3 の HTTP を有効にしない (現行 Rust の control / custody を使い続ける) |
| **XP1b** QUIC と HLO2 | S4 (flag day) | ngtcp2 + OpenSSL の QUIC で HLO2 (security M02)、M03 の mtls_outer (QUIC と TCP+TLS の peer 用)、M05 (dedup)、SESS の `boot_id16`・`migrate`・`resume` (P9)。上位は TXF2 / SYNC を QUIC と TCP+TLS で動かす | `synergos-net/native/quic/`、`synergos-net/native/transport/` | XP1a、S2、S3、T2 と P4 (Cernere の SPEC-CR-membership-issuer と -node-roster が前提) | AT-SY-TP-03, 04, 08, 09, 11, 15、TG-01、TG-11 | flag day の前は、その組織を Rust 実行時に留める (transfer §5.2) |
| **XP2** LAN・同一機内の peer・経路選択 | S4 | M04 の段 0〜3、M08 (目隠し beacon)、M09 (同一機内の peer 転送)、TCP+TLS の peer 間の本番利用 | 同上、`synergos-ipc/native/` | XP1b。directory の `site_beacon_key` (P3) は S3 (control) で入っていること | AT-SY-TP-02, 10, 12, 13、TG-03 | caps から `smx_v1` / `local_shm_v1` を落とせば QUIC だけに戻る |
| **XP3** WSS と relay の下層 | S6 | M06、native の WSS (mtls_inner)、M04 の段 4 と 6。relay v2 の C++ 実装 (transfer M12、security M06) の WSS 下層 | `synergos-net/native/transport/`、`synergos-relay/native/` | XP2、T3 | AT-SY-TP-01, 05, 18、TG-10。**完了条件**: オーナー決定 7 の C++ relay 受入ゲートを、本フェーズの成果 (QUIC と WSS の両経路) で通すこと。通るまで relay を配備せず、listener は tailnet IP にだけ bind する | `carrier_wss_v1` を落とす。relay は QUIC (UDP 443) だけで運用 |
| **XP4** WebRTC と web peer | S6 | M03 の dtls_fp_sig (DataChannel 1 本 + SMX1)、M04 の段 5、M10 (既定は無効) | `synergos-net/native/transport/` | XP3、TQ3、TQ4 (Cernere の web-session)、P10 | AT-SY-TP-06, 07, 14、AT-SY-TP-15 (WebRTC 側) | `carrier_webrtc_v1` と `web_peer_v1` を落とす |
| **XP5** WebTransport (条件付き) | S6 以降 | nghttp3 + WT 層で、native (mtls_inner) と web | 同上 | XP4、TQ5 | AT-SY-TP-05 (WT 側)、XG-03 | `carrier_wt_v1` を落とす |

### 5.2 互換性と flag day

- carrier の追加は、`synergos/2` の flag day (組織ごとに 1 回、security と transfer で共有) の中で行う。`synergos/1` の上には、どの carrier も提供しない。
- flag day の時点で、SESS の `caps` に P4 の bit を全部定義しておく。XP2 以降の carrier は、両端の `caps` の積集合に bit がある場合だけ使う。古い C++ の daemon は bit を立てないので、QUIC だけを使い続ける。だから 2 回目の flag day は要らない。
- owner 決定 7 との関係: C++ relay が受入ゲートを通るまで、`synergos-node` の listener は、carrier によらず tailnet IP にだけ bind する (同一機内の peer 転送はネットワークに出ないので対象外)。XP1a の TCP+TLS は S3 で control・custody の HTTP の下層として先に入るが、peer 間で使うのは S4 の flag day からである。インターネット向けの TCP 443 / UDP 443 の listener は、ゲートを通った後に、card の `topo.listen_carriers` に載った relay / edge / seed の役割にだけ開く (TQ10)。
- 現行 Rust には何も足さない。Rust の relay と `synergos-net/src/{conduit,tunnel}` は C++ に移さず、退役する。

### 5.3 影響範囲

| モジュール | ドメイン | 変更 |
|---|---|---|
| `synergos-net/native/transport/` (新設) | network-transport | M01, M02, M03, M04, M05, M06, M07, M08, M10 |
| `synergos-net/native/quic/` (security M02 で新設) | network-transport | ngtcp2 の結合、HLO2、受付パイプライン |
| `synergos-relay/native/` (新設) | network-transport | relay v2 の WSS 下層と上限 (M06, M07) |
| `synergos-ipc/native/` | network-transport | M09 同一機内の peer 転送 (既存の `local_stream` に server 側の検証と ring を足す) |
| `synergos-core/native/` | mesh-core | `PeerSession` の利用、`NetworkSnapshot` の項目 |
| `synergos-control/native/` | control-plane | directory に `site_beacon_key` を足す (P3) |
| `abuse-policy.yaml`、`fuzz/registry.json`、`deps-approvals.json` | quality-gates (security で新設を提案) | transport の行・decoder・依存の登録 |

## 6. 検証計画

### 6.1 受入試験

| 試験 | 内容 | 合格条件 | 対象 |
|---|---|---|---|
| AT-SY-TP-01 | `udp-blocked` で、directory の peer との接続 (直接の WSS、relay の WSS) | p95 3 秒以内に SESS_OK。状態表示が実際の carrier を示す | XG-01 |
| AT-SY-TP-02 | `lan` と `wan30` で 4 GiB を TCP+TLS+SMX で送る | ≥5 Gbps / 素の TLS の ≥90 % | XG-02 |
| AT-SY-TP-03 | carrier ごとの確立の往復数をパケットキャプチャで数える | XG-03 の値以下。stream ごとの追加往復が 0 | XG-03 |
| AT-SY-TP-04 | QUIC / TCP / WSS で、記録した Hello・SESS・LCT を別の接続に再生する。HLO1 のマジックを送る | 認証成功 0。HLO1 は型付き close | XG-04、R1 |
| AT-SY-TP-05 | `tls-inspect` の下での native の WSS / WT。内側の証明書を差し替える | 正規の組は成立する。差し替えは `0x5301` か `0x5311` | XG-04 |
| AT-SY-TP-06 | WebRTC の offer / answer の再生、fingerprint の差し替え、他人宛ての answer、期限切れ | すべて拒否。DTLS は中止 | XG-04 |
| AT-SY-TP-07 | web の nonce の再利用、別の Origin、攻撃者のサーバが受けた署名 (別のホスト名・ポート) の本物のサーバへの転送、`exp` が 15 分を超える token | すべて拒否 | XG-04、XG-11 |
| AT-SY-TP-08 | 認証しない接続 64 本 (各 carrier) を開いたまま、500 クライアントを接続する | 他の受付の遅れ ≤1 秒。500 本を 10 秒以内 | XG-05、R2 |
| AT-SY-TP-09 | 同時 dial を 1000 回 (遅延・到着順・時計のずれを乱数で変える)。加えて、(a) 経路の格上げ (`migrate`) を同時 dial と重ねる、(b) PeerId の大きい側が再起動して張り直す (`boot_id16` が変わる)、(c) `migrate` に他人のセッション ID を入れる | 生き残りがちょうど 1 本で両端の結論が一致、1000/1000。(a) 合意した移行は閉じられない。(b) 新しいセッションが残る。(c) 通常の新規セッションとして dedup される | XG-06、R3 |
| AT-SY-TP-10 | 転送中に primary の carrier を落とす (QUIC → TCP、TCP → WSS、直結 → relay) | 10 秒以内に再開。再送は未確認の範囲だけ | XG-07 |
| AT-SY-TP-11 | 1 peer が 3 つの carrier で同時に窓いっぱいまで送る。認証前の接続に巨大な入力を送る | peer のメモリ ≤64 MiB。認証前 ≤64 KiB。他の peer は影響を受けない | XG-08 |
| AT-SY-TP-12 | beacon の全 record の走査、epoch 間の相関、Public 網・cidr 外での送信 | 固定識別子 0、相関なし、送信 0 | XG-09 |
| AT-SY-TP-13 | 同一機内の peer 転送で、別ユーザーのプロセスからの接続、同じ node_id を名乗る接続、ring の書き換え (TOCTOU) | 拒否。検証済みの内容は変わらない | XG-10 |
| AT-SY-TP-14 | web セッションから禁止された全操作を試す | すべて RESET (`0x5303`) | XG-11 |
| AT-SY-TP-15 | 同じ stream 意味の試験 (半閉鎖・RESET・STOP_SENDING・優先度の逆転・逆圧) を QUIC と、TCP+TLS 上の SMX1 と、WebRTC の DataChannel 1 本上の SMX1 で回す | 3 つの carrier で結果が一致する | §4.1 |
| AT-SY-TP-16 | OpenSSL と Monocypher で同じ鍵・同じメッセージの Ed25519 の署名と検証を比べる | byte 単位で一致 | D-X04 |
| AT-SY-TP-17 | 分類器が拒否する宛先 (RFC1918 の外部指定、メタデータ endpoint) への dial。dial の並列上限 | packet の送信 0。上限を超えない | §4.4、M22 |
| AT-SY-TP-18 | relay へ 64 MiB のメッセージ、認証なしの join、join 前の中継、無通信の放置を試す | 1009 / close。中継 0。idle timeout で切断 | R4 |

- fuzz: `transport.smx`、`transport.ws`、`transport.ws_upgrade`、`transport.mdns`、`transport.rtc_signal`、`transport.web_challenge`、`transport.local_frame` を `fuzz/registry.json` に登録し、security M23 の運用 (マージごとに 30 秒、夜間に 1 時間) に乗せる。
- OS 行列: Windows・Linux・macOS のそれぞれで AT-SY-TP-02, 08, 09, 13 を実行する。Windows で通っても、Linux と macOS の実行時の同等性の証拠にはならない (`cpp-migration.md`)。外部網やクラウドの前提が揃わない試験は「未検証」と報告する。

### 6.2 計測環境

transfer §6.3 の network namespace の構成に、`udp-blocked` (nftables で UDP を落とし、squid で CONNECT だけを許す) と `tls-inspect` (mitmproxy 相当で再署名し、テスト用 CA を OS ストアに入れる) を足す。Windows と macOS は実機か VM で行う。

## 7. 未決事項と判断者

| # | 問い | 判断者 | 既定の扱い (回答までの仮置き) |
|---|---|---|---|
| TQ1 (決定済み 2026-12-13: 推奨案を採る。`redesign-cpp-overview.md` §0.1) | QUIC スタックを ngtcp2 で確定するか。XP1b の計測で TG-01 / TG-03 を満たさない場合に msquic (OpenSSL 版) へ替えるか | neco | ngtcp2 |
| TQ2 | OpenSSL を全 OS で source からビルドしてピン留めする方針に、custody (POSIX はシステムの OpenSSL、Windows は bcrypt) も揃えるか | neco | transport だけピン留め。custody は現状のまま |
| TQ3 | native 同士の WebRTC を既定で有効にするか (QUIC + STUN の同時 open と relay で足りる場合が多い) | neco | 既定は無効。caps bit だけ定義 |
| TQ4 | ブラウザの `web` 区分を作るか。作るなら Cernere に web-session の profile を依頼するか | neco + Cernere オーナー | 作らない (D-X08 の A だけ) |
| TQ5 | WebTransport (XP5) を作るか、いつ作るか (ブラウザの対応状況と nghttp3 の WT 対応を見て) | neco | 作らない。ブラウザは WSS |
| TQ6 | session に結び付けた TCP の bulk lane (D-X06 の C) を足すか | neco (XP2 の計測の後) | 足さない。bit だけ予約 |
| TQ7 | 新しい close / error code (`0x5310 transport_protocol`、`0x5311 binding_failed`) の値 | security の Q-SY-1 と一緒に | 仮の値で vector を作る |
| TQ8 | `max_pending_handshakes` の既定値 (security 64 / transfer 256、transfer Q18) と、全 carrier で共有する方式でよいか | neco | 共有。値は 64 |
| TQ9 | mDNS を既定で有効にする網の範囲 (Windows の Private / Domain、macOS と Linux の判定方法) と、`site_beacon_key` を control が配ること (P3) | neco | site_map の cidr の中だけで有効 |
| TQ10 | C++ relay の受入ゲートの後、relay / edge / seed 以外のノードにも、インターネット向けの TCP / WSS listener を開くことを許すか (オーナー決定 7 の範囲) | neco | 許さない |
| TQ11 | 実行器 | (統合済み) | `redesign-cpp-architecture.md` の AQ1 (standalone Asio + C++20 coroutine) に統合した。本書のインタフェースは実行器に依存しない形のまま |
| TQ12 | libdatachannel と libjuice の MPL-2.0 を受け入れるか (方針: MPL のファイルは改変しない。配布物に MPL ソースの入手先を記載する) | neco | 受け入れる前提で XP4 を計画 |

## 8. 参考資料

- RFC 8446 (TLS 1.3)、RFC 5705 / RFC 9266 (TLS exporter とチャネル束縛)、RFC 9000 / 9001 / 9002 (QUIC)、RFC 9221 (QUIC datagram)、RFC 8305 (Happy Eyeballs v2)、RFC 6455 (WebSocket)、RFC 8441 (HTTP/2 での WebSocket)、RFC 9218 (HTTP の優先度)、RFC 6762 / 6763 (mDNS / DNS-SD)、RFC 8831 / 8832 (WebRTC DataChannel)、RFC 8827 (WebRTC のセキュリティ構成)、RFC 8260 (SCTP の stream scheduler)、RFC 5389 (STUN)、draft-ietf-webtrans-http3 (WebTransport over HTTP/3)。
- 本 repo: `spec/plan/redesign-security.md`、`spec/plan/redesign-transfer-efficiency.md`、`spec/plan/cpp-migration.md`、`spec/feature/native-contracts.md`、`spec/feature/native-trust.md`、`spec/feature/content-http.md`、`synergos-ipc/native/`、`synergos-net/src/quic/mod.rs` (置き換え対象)、`synergos-relay/src/` (置き換え対象)。
- 並行文書: `spec/plan/redesign-cpp-ipfs-content.md`、`spec/plan/redesign-cpp-architecture.md`。
