# Synergos 再設計 — C++ 全体構成と移行計画

- 作成日: 2026-12-13
- 対象: Synergos `design/cpp-multi-transport-ipfs` @ de7300a (main 系列。Revisor の審査テスト `scripts/verify.cmd` は PR #257 のブランチ `feat/native-path-policy` の 52fcfee にあり、本ブランチには未取込。S0 は Revisor #257 のマージを依存に持つ)
- 関連テーマ: 本書は C++ 再設計の 3 文書のうち「全体構成と移行計画」の正本。同時に書かれる 2 本は `spec/plan/redesign-cpp-transports.md` (複数通信手段の層。以下「通信文書」) と `spec/plan/redesign-cpp-ipfs-content.md` (IPFS 内容形式とファイルストリーム。以下「IPFS 文書」)。既存の 3 テーマ文書 `spec/plan/redesign-security.md`・`spec/plan/redesign-transfer-efficiency.md`・`spec/plan/redesign-ai-game-dev.md` (以下 security / transfer / ai-game) の契約・フェーズ・オーナー決定を前提にし、本書はそれらを置き換えない。束ねて 1 本の順序と 1 つの構成にする。
- 根拠資料: `spec/plan/cpp-migration.md` (以下 cpp-migration)、`spec/plan/full-migration-progress.md` (進捗)、`spec/plan/native-custody-transaction.md`、`spec/domains/*.domain.json`、`CMakeLists.txt` と各 `native/CMakeLists.txt`、`praesidium.json`、`fuzz/registry.json`、`.anatomia/layers.json`、`Cargo.toml`、`.cargo/config.toml`、`scripts/measure-build-memory.py`、`scripts/gate/*.mjs`、各 crate の `src/`。
- 前提の利用者決定 (2026-12-13): (1) Rust から C++20 へ作り直す。(2) 通信手段は QUIC に加え TCP+TLS 1.3、WebSocket / WebTransport、WebRTC DataChannel、LAN 直結 (mDNS)、同一機内ローカル転送。(3) 内容は IPFS の形式 (CIDv1、multihash(BLAKE3)、UnixFS / DAG、CAR、Bitswap 相当) を採る。公開 IPFS 網にはつながない。会員と名簿の正本は Cernere。(4) Rust の CI は廃止済みで、審査は `scripts/verify.cmd` (CMake ビルド + ctest + Node ゲート)。

## 0. 結論 (先に)

- **構成**: 実行ファイルは `synergos-node` (daemon。member / seed / archive / edge / relay の mode を持つ 1 バイナリ、SPEC-SY-node-roles)、`synergos-custody` (custody-transfer / custody-admin。security M08 で別プロセス)、`synergos-control` (control-node / control-admin)、`synergos` (CLI。IPC v2 の client) の 4 本。ライブラリは下から **基盤 → codec → 信頼 → 通信 → 内容 → 同期 → サービス** の 7 層で、上向きの依存と同層の循環を CMake の target 依存と Revisor ゲートで禁じる (SPEC-SY-arch-layering)。ソースは既存の `<module>/native/` に置き、新しいトップレベルの横断ディレクトリは作らない (cpp-migration の方針を継ぐ)。
- **非同期実行**: standalone Asio + C++20 coroutine を採る。L0 にコルーチンの戻り型 `synergos::exec::task<T>` (= `asio::awaitable<T>` の別名) と結果型 `synergos::result<T>` を定義し、その上に自前の薄い「構造化並行性」層 (`task_scope`、締切、境界付き channel) を置き、`detached` の起動・ロック保持中の `co_await`・境界の無いキュー・直列 accept を **型と lint で書けなくする** (SPEC-SY-arch-structured-concurrency)。2026-12-11 のレビューで多かった欠陥 4 種はこの規約で構造的に塞ぐ。
- **UI**: UI は当面作り直さない。C++ daemon と UI の境界を IPC v2 (SPEC-SY-ipc-v2 + SPEC-SY-ipc-capability、外殻は SPEC-SY-local-broker) だけにし (SPEC-SY-arch-ui-boundary)、Tauri (React) を主のデスクトップ面に、egui は parity 基準として残してから退役、admin-ui は凍結 (運用画面は Curare 側に 1 本化、ai-game M26)、Ars プラグインは Rust のまま IPC v2 client にする。デスクトップ外殻の最終形 (Tauri の Rust 外殻を残すか C++ の webview 外殻に替えるか) は AQ2。
- **依存**: 取得は `FetchContent` の URL + SHA-256 だけ、オフライン再現 (`FETCHCONTENT_FULLY_DISCONNECTED`) を必須、ライセンスは許可表、新規依存は承認行 (security M29 の `deps-approvals.json`) と `praesidium.json` 登録と同じ変更でしか入らない (SPEC-SY-arch-dependency-intake)。重い依存 (QUIC / TLS / WebRTC) の選定は通信文書、BLAKE3 / CID / CAR の選定は IPFS 文書が持ち、本書は取り込み規則と予算を持つ。
- **移行**: 1 本の順序 **S0〜S8** に security P0〜P6、transfer T0〜T5、ai-game A0〜A5、通信文書・IPFS 文書のフェーズを並べる (§6.2)。peer の切替は既存方針どおり組織ごとに 1 回の flag day で、同じ組織に Rust ノードと C++ ノードを混在させない (security D-22)。flag day より前に、ネットワークを持たない **ローカル専用の C++ daemon (S2)** を作り、UI・CLI・既存データの取込を先に受け入れる。既存データは消さずに取り込み、巻き戻し期間は transfer §5.3 に従う (SPEC-SY-arch-cutover)。
- **検証**: ctest のラベルで単体 / vector / fuzz 再生 / 多ノード / 計測を分け、Windows では「決定的なシミュレーション transport」と同一機内の多プロセス試験までを確かめる。Linux / macOS の実行時の同等性は別ホストが要り、無い間は「未検証」と記録する (SPEC-SY-arch-evidence、cpp-migration の Completion gate)。

## 1. 背景・ゴール・非ゴール

### 1.1 背景

- C++ 化は 2026-10-17 に始まり、2026-10-25 に全面移行へ広がった (cpp-migration「Authorization and outcome」)。進んでいるのは「部品」だけで、実行ファイル・listener・非同期実行の土台はまだ無い。進捗の記録 (full-migration-progress) が繰り返し書くとおり、custody の要求境界とジャーナルは「production caller の無い static library」で、`synergos_native_options` の上に積まれた 4 つの static library (`synergos_ipc_native`、`synergos_version_native`、`synergos_custody_native`、`synergos_trust_native`) と fuzz 9 本、ctest 約 10 件がある。
- 既存の部品は層の宣言を持つが (`.anatomia/layers.json` の infrastructure / domain / application)、それは「ファイルの性格」であって「ライブラリ間の依存の向き」ではない。今後 QUIC・TLS・WebRTC・CID・blockstore・同期が入ると、どこが何に依存してよいかの規則が無ければ、Rust 版の `synergos-core` (1.8 万行、daemon.rs と ipc_server.rs に責務が集中) と同じ形に戻る。
- 非同期実行の土台が決まっていない。Rust 版は tokio で、2026-12-11 のレビューでは並行性の欠陥 (ロック保持中の await、タスクリーク、子タスクが止まらない、accept 直列) が多く指摘された (このレビューの記録は本 repo には無く、利用者の要約による)。security の NR-1 (accept を直列にしない) も同じ欠陥の一例である (`synergos-net/src/quic/mod.rs:445-465`)。C++ で同じ実行モデルを無規約に書けば同じ欠陥がもっと危険な形 (use-after-free) で出る。
- 3 テーマ文書はそれぞれフェーズ表を持つ (security P0〜P6、transfer T0〜T5、ai-game A0〜A5) が、どれも「同じ flag day」とだけ書いて相互の順序を持たない。今回の通信手段の追加と IPFS 形式の採用はさらに 2 つの系列を足す。並行開発 (複数セッション・複数 PR) を回すには 1 本の順序と作業単位が要る。
- Rust の CI は廃止済み (f1c0e88) で、`.cargo/config.toml` の `jobs = 1` は Windows で Rust のコンパイルがプロセス資源の上限を越えたための措置だった (cpp-migration「Review correction」: review 3182 が Rust workspace のコンパイル中に 30 分で時間切れ)。C++ 側でも重い依存 (QUIC / TLS / WebRTC) が入るとビルドの時間とメモリが審査の時間枠を圧迫する。

### 1.2 ゴール (測定可能な到達条件)

| ID | ゴール | 測り方 |
|---|---|---|
| AG1 | 層の依存の逆流と循環が 0 | §2.4 のゲート (`scripts/gate/native-layers.mjs`) が全 target で緑 |
| AG2 | `detached` 起動・ロック保持中の `co_await`・境界の無いキューが 0 | §3.4 の lint ゲートが緑。AT-SY-SEC-23 (洪水) で RSS が基準 + 256 MiB 以内 |
| AG3 | daemon を止めたとき全タスクが 5 秒以内に終わる | 多ノード試験の停止ケース (§7.4 MN-04) で leak 検出 0 |
| AG4 | 既存の CLI・Tauri・Ars プラグインが C++ daemon (S2) で動く | §6.3 S2 の受入条件 |
| AG5 | 既存データ (`manifest.json`・`state.json`・履歴・`projects.json`・custody) を 1 バイトも消さずに取り込める | §6.5 の取込試験 (旧配置と新配置の全 object の byte 比較) |
| AG6 | 新規依存はすべて URL + SHA-256 固定・承認行・許可ライセンス | §5 のゲートが緑 |
| AG7 | `scripts/verify.cmd` の clean build + ctest が審査枠内 | clean build ≤ 25 分・ピーク private bytes ≤ 8 GiB (暫定値。AQ5) を `scripts/measure-build-memory.py` で記録 |
| AG8 | 各フェーズの受入記録が「Windows で確認」「Linux / macOS は未検証」を区別している | SPEC-SY-arch-evidence の記録形式 |

### 1.3 非ゴール

- 個々の通信手段の設計 (QUIC ライブラリ、TLS の実装、WebRTC の選定、NAT 越え) は通信文書が持つ。本書はその置き場・層・依存規則・順序だけを決める。
- CID / multihash / UnixFS / CAR / Bitswap 相当の形式と blockstore の設計は IPFS 文書が持つ。
- 認可・失効・受領証・会員資格の契約は security、転送 wire・manifest v2・トポロジは transfer、object model・worktree は ai-game が持つ。本書は再定義しない。
- 公開 IPFS 網への接続、DHT (DHT1 は移植しない、transfer M10)、Cernere の発行機能の代替は扱わない。
- 現行 Rust 実行時の改修 (オーナー決定 6。Rust 側は security M34 / transfer M33 の設定と計測だけ)。

## 2. 目標の C++ 構成

### 2.1 実行ファイル

| 実行ファイル | 置き場 (所有ドメイン) | mode / 役割 | 根拠 |
|---|---|---|---|
| `synergos-node` | `synergos-core/native/app/` (mesh-core) | member / seed / archive / edge / relay。mode は Cernere 署名 card の `roles` の部分集合だけ (SPEC-SY-node-roles)。ワークステーションでは Windows Service / LaunchDaemon / systemd (ai-game NR-AG-5)。単一インスタンス (NR-AG-8) | transfer「One binary; roles are per-process modes」 |
| `synergos-custody` | `synergos-custody/native/app/` (opaque-custody) | custody-transfer / custody-admin。Internet 向け mode と custody-admin の同居は起動時に拒否 (SPEC-SY-custody-topology) | security M08 |
| `synergos-control` | `synergos-control/native/` (control-plane、security P3 で新設) | control-node / control-admin。会員・名簿の発行鍵を持たない (オーナー決定 8) | security M10、transfer M10 |
| `synergos` (CLI) | `synergos-core/native/cli/` (mesh-core) | IPC v2 の client。daemon 内部のライブラリを直接呼ばない。`doctor`・`migrate`・`manifest downgrade`・`custody export-v1` の運用コマンドもここ | ai-game NR-AG-10、transfer §5.3 |

relay は `synergos-node` の mode とする (transfer の「1 バイナリ」に従う)。ただし relay だけの配備では Internet 向けの小さなバイナリを望む運用もあり、`synergos-relay/native/` に relay 専用の link 構成 (同じライブラリ、mode を relay に固定) を置くかは AQ7。**1 node = 1 プロセスを正とする。** 1 つの `node_id` (Cernere 署名 card の peer) は 1 つの `synergos-node` プロセスだけが担い、seed・archive・edge は同じプロセスの mode、chunk-store は link される library であって、別プロセスの node ではない (custody と control は node ではなくサービスなので別プロセス)。したがって「同一機内の peer 転送」(通信文書の SPEC-SY-transport-local) は、同じ機械・同じ OS ユーザーで動く **別の `node_id` を持つ 2 つの `synergos-node` 同士** の転送と定義し、1 プロセス内の mode 間のやり取り (関数呼出) とも、UI と daemon の間の局所 IPC とも区別する。`synergos-chunkstore` は実行ファイルではなく、seed / archive / edge / custody だけが link するライブラリ (transfer M27、chunk-store ドメイン新設案)。

### 2.2 ライブラリの層 (下から)

| 層 | 主なライブラリ (CMake target) | 内容 | 置き場 (所有ドメイン) | 既存 / 予定 |
|---|---|---|---|---|
| L0 基盤 | `synergos_base` | 型付きエラーと結果型 `synergos::result<T>` (= `expected<T, error>`、NR-7)、`Secret<T>` と秘匿 formatter (NR-6)、構造化ログ、単調時計と締切、`byte_buffer` / `buffer_chain` (所有と借用の区別)、境界付き確保 | `synergos-core/native/base/` (mesh-core) | 予定。`synergos-net/native/trust/error.cpp` の型付きエラーを移す |
| L0 基盤 | `synergos_exec` | 非同期実行 (§3): コルーチンの戻り型 `synergos::exec::task<T>` (= `asio::awaitable<T>` の別名。公開ヘッダに Asio が出る唯一の target)、`io_context` 群、`task_scope`、`with_deadline`、`bounded_channel`、CPU / ファイル I/O の pool、OS の子プロセス起動 `spawn_child()` (NR-5) | `synergos-core/native/exec/` (mesh-core) | 予定 |
| L1 codec | `synergos_ipc_native` | IPC frame (4 byte LE 長 + 1 MiB 上限、SPEC-SY-native-framing)、IPC v2 の request id / chunk / job 型 | `synergos-ipc/native/` (network-transport) | frame は既存。v2 は予定 |
| L1 codec | `synergos_codec` | MessagePack (境界付き decode、SPEC-SY-decode-bounds)、JSON (Lapilli::core の `lapilli::json` の包み、SPEC-SY-json-codec)、JCS | `synergos-ipc/native/codec/` (network-transport) | JSON は既存 (`synergos/codec/json.hpp`)。MessagePack は予定。JCS は trust に既存で、移すかは §2.5 |
| L1 codec | `synergos_cid` | CIDv1・multihash (BLAKE3 0x1e)・UnixFS / DAG-PB 相当・CAR v1 / v2 の codec。**純粋関数のみ。I/O を持たない** | `synergos-core/native/content/codec/` (mesh-core) | 予定 (IPFS 文書が形式を決める) |
| L1 codec | `synergos_version_native` | 相対パス・version state・manifest format 1 / 2 の codec、path policy (PR #257) | `synergos-core/native/` (mesh-core) | 既存 |
| L2 信頼 | `synergos_trust_native` | 署名封筒、LCT v1、受領証 v2、membership codec、node card / ProjectRoster / RosterStatus の検証 | `synergos-net/native/trust/` (network-transport、security D-24) | 既存 |
| L3 通信 | `synergos_transport` | transport 抽象 (stream / datagram、接続の識別、締切)、QUIC・TCP+TLS 1.3・WebSocket / WebTransport・WebRTC DataChannel・LAN (mDNS)・同一機内ローカル転送の各実装、HLO2 session (SPEC-SY-hlo2-session-binding) と受付パイプライン、peer wire v2 の stream 多重化、決定的シミュレーション transport (試験用) | `synergos-net/native/transport/` (network-transport) | 予定 (通信文書が実装を決める) |
| L3 通信 | `synergos_local_ipc` | 同一ユーザーの named pipe / Unix socket (SPEC-SY-native-local-transport) | `synergos-ipc/native/` (network-transport) | client は既存。server は予定 |
| L4 内容 | `synergos_content` | blockstore (`.synergos/objects/`、不変・単一書込、transfer M02)、DAG の組立と走査、ファイルストリーム (範囲読取・Bao 検証)、Bitswap 相当 / TXF2 の要求と応答の状態機械、local index (SPEC-SY-local-index) | `synergos-core/native/content/` (mesh-core) | 予定 (IPFS 文書が形式、transfer が TXF2) |
| L4 内容 | `synergos_chunkstore` | CDC・pack・GC (常時稼働の役割だけ) | `synergos-chunkstore/native/` (chunk-store 新設案) | T5 |
| L5 同期 | `synergos_sync` | manifest v2 / object model・version・history (保持ロック、displaced)・conflict・presence・ref-sync・replication stream・worktree-apply・lock cache・hook の sandbox 起動 | `synergos-core/native/sync/` (mesh-core) | 予定 |
| L6 サービス | `synergos_ipc_server` | IPC v2 server、IPC capability、job 管理、`Subscribe` | `synergos-core/native/service/` (job は mesh-core) と `synergos-ipc/native/` (codec) | 予定 |
| L6 サービス | `synergos_control_api` | directory 配布・heartbeat・失効バンドル配布・事件 API・Cernere への中継 | `synergos-control/native/` (control-plane) | 予定 (security P3) |
| L6 サービス | `synergos_custody_native` | custody の要求境界・ジャーナル・耐久書込・受領証・transfer v2 | `synergos-custody/native/` (opaque-custody) | 部品は既存。HTTP 面は予定 |
| L7 実行ファイル | §2.1 | 配線 (composition root) だけ。業務の判断を書かない | 各 `app/` | 予定 |

HTTP (custody・control) の受け口は L3 通信層の TCP+TLS の上に置く共通の HTTP/1.1 server 部品 (`synergos_http`、`synergos-net/native/http/`) とする。HTTP の基線 (security M32) と Host / Origin 検査はこの部品が持ち、各サービスはルートと認可宣言だけを書く。HTTP のライブラリ選定は通信文書と揃える (AQ9)。旧 `content_http` (SPEC-SY-content-http) は C++ へ移植しない (`redesign-cpp-overview.md` B10、IPFS 文書の変更提案 P4)。

### 2.3 依存図

```
L7  synergos-node   synergos-custody   synergos-control   synergos(CLI)
        |                 |                  |                 |
L6  ipc_server ------ custody_native ---- control_api          |
        |    \            |   \              |                 |
L5    sync    \           |    \             |                 |
        |      \          |     \            |                 |
L4   content  chunkstore  |      \           |                 |
        |   \     |       |       \          |                 |
L3  transport  local_ipc  http ----+---------+------- local_ipc(client)
        |          |       |
L2    trust -------+-------+
        |
L1  codec  cid  ipc_native  version_native
        |
L0  base  exec
```

- 依存は上から下だけ。同層の依存は表 §2.4 の許可行だけ。L1 codec は I/O と `synergos_exec` を持たない (fuzz と golden vector の対象を純粋関数に保つ)。
- CLI は L1 (`synergos_ipc_native`・`synergos_codec` と、それらが使う L0 `synergos_base`) と `synergos_local_ipc` の client 部分だけを link する。daemon の L4 / L5 を link しない (UI 境界と同じ理由。§4)。
- `synergos_chunkstore` を link してよいのは `synergos-node` の seed / archive / edge mode の composition root と `synergos-custody` だけ。member の経路から参照されないことを Anatomia の依存規則で検査する (transfer §4.30 と同じ)。

### 2.4 層の契約

- 契約 SPEC-SY-arch-layering (正本: 本書):

  > Native libraries are assigned to exactly one layer: L0 base (`synergos_base`, `synergos_exec`), L1 codec, L2 trust, L3 transport, L4 content, L5 sync, L6 service, L7 executable. A target may link only targets of a strictly lower layer, plus the same-layer edges listed in this contract: L1 `synergos_cid` → L1 `synergos_codec`; L1 `synergos_ipc_native` → L1 `synergos_codec`; L1 `synergos_version_native` → L1 `synergos_codec` (JCS and the JSON wrapper of SPEC-SY-json-codec); L3 `synergos_http` → L3 `synergos_transport`; L4 `synergos_chunkstore` → L4 `synergos_content`. Cycles are forbidden at target and at directory level. L1 codecs perform no I/O, own no threads and do not include `synergos_exec`; they are pure functions over bounded input (SPEC-SY-decode-bounds). L0 defines `synergos::result<T>` (in `synergos_base`) and the coroutine return type `synergos::exec::task<T>`, an alias of `asio::awaitable<T>` (in `synergos_exec`). As the single exception to the next rule, public headers of `synergos_exec` may include Asio, and public headers of L3 and above that declare coroutines include it transitively through `synergos_exec`; they must not name any other Asio type in their own declarations (sockets, executors and buffers stay behind Synergos types). L1 and L2 public headers never include Asio. Third-party headers of TLS, QUIC and WebRTC libraries must not appear in any public header under `include/`; they stay in `.cpp` files of the layer that owns them. L7 executables contain wiring only. Each native source lives under the `native/` directory of the module whose domain owns it (`spec/domains/*.domain.json`); no cross-domain top-level directory is introduced. A Revisor gate (`scripts/gate/native-layers.mjs`) reads the CMake target graph and a checked-in layer table and fails on any violation.

- 仕組み: 層の表は `spec/data/native-layers.json` (新設) に target → 層を書く。ゲートは `cmake --graphviz` の出力と表を突き合わせ、許可外の辺・循環・公開ヘッダ中の第三者ヘッダ (`#include <asio` 等) を検出する。`.anatomia/layers.json` (ファイル単位の infrastructure / domain / application) とは軸が違うので併用する。L1〜L5 の `.cpp` は従来どおり domain、L3 の OS 依存部分と L6 は infrastructure、L7 と tests は application に分類する。
- 失敗時: ゲートが赤ならマージしない。既存の 4 library は S0 で表に登録する (`synergos_trust_native` は L2、他は L1。`synergos_custody_native` は L6 だが現状は L2 にしか依存しないので違反は無い)。
- 担保手段: ローカル検証ゲート (verify.cmd に登録)。

### 2.5 既存部品の扱い

| 既存 | 行き先 | 備考 |
|---|---|---|
| `synergos-ipc/native/frame.cpp` | L1 `synergos_ipc_native` のまま | IPC v2 の chunk はこの上 |
| `synergos-ipc/native/local_channel.cpp`・`local_stream_*.cpp` | L3 `synergos_local_ipc` へ分ける | client 側は既存。server と accept は S2 で追加 |
| `synergos-core/native/*` (version、manifest codec) | L1 `synergos_version_native` | PR #257 の path policy も同じ library |
| `synergos-net/native/trust/*` | L2 のまま | `jcs.cpp` は L1 `synergos_codec` へ移すと custody / control が trust を経ずに使える。移動は S1 の 1 PR で行い、公開ヘッダの位置は互換の転送ヘッダで残す |
| `synergos-custody/native/*` | L6 | digest (POSIX はシステムの OpenSSL 3、Windows は bcrypt) は、通信層がピン留めした OpenSSL を持ち込むと 1 プロセスに OpenSSL が 2 版入りうる。**S3 着手前に「OpenSSL の取り込みを全モジュールで揃えるか」(通信文書 TQ2 = AQ12) を決める**。代替案は custody の digest を BLAKE3 (IPFS 文書と共有の公式 C 実装) と自前の SHA-256 に寄せ、custody から OpenSSL を外すこと (transfer M01 の単一パスとも合う) |
| `synergos-ipc/native/codec/json.cpp` | L1 `synergos_codec` | JSON の唯一の入口 (SPEC-SY-json-codec)。version・trust・custody はここを link し、Lapilli / nlohmann_json を直接は include しない |
| `fuzz/` | quality-gates ドメインのまま | 新 decoder は §7.2 |

## 3. 非同期実行モデル

### 3.1 比較

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| **A. standalone Asio (1.30 系) + C++20 coroutine (`asio::awaitable`) + 自前の構造化並行性層** | 5 (資料・実例が最も多い。Networking TS の系譜) | 4 (IOCP / epoll / kqueue を 1 本で吸収。io_uring は `ASIO_HAS_IO_URING` で任意) | 4 (キャンセルスロットと `parallel_group` はあるが、構造化は自前の層で強制する) | 5 (3 OS・TCP / UDP / timer / named pipe / file を 1 つの executor で。QUIC・TLS・WebRTC の I/O 非依存ライブラリを UDP socket の上で駆動できる) |
| B. libuv + 自前の coroutine 包み | 4 | 2 (C の callback API を全部 awaitable に包む。named pipe は対応、file I/O は thread pool) | 3 (キャンセルとタイムアウトは自前で全部) | 3 (Node 系の実績はあるが C++ の RAII と相性が悪い) |
| C. 自前 io_uring + IOCP (+ kqueue) | 2 | 1 (3 系統の reactor / proactor を自作し保守) | 3 (最大性能の余地はあるが正しさの検証が重い) | 2 (目的は資産共有の信頼性。性能の律速は窓と I/O 回数で、reactor ではない: transfer M08) |
| D. C++20 coroutine だけ (reactor 無し、OS 別の待機を直接) | 2 | 1 (C と同じ自作に加え、スケジューラも自作) | 2 | 1 |
| F. A の上に型消去した独自の task 型を被せ、Asio を公開ヘッダから完全に隠す | 3 | 1 (awaitable の全操作・キャンセルスロット・executor 伝播を包み直す自作が要り、1 回の await ごとに確保と間接呼出が増える。包みの欠陥がそのまま並行性の欠陥になる) | 4 | 3 (ビルドの include は減るが、費用に見合わない) |
| E. Boost.Asio + Boost.Cobalt / stdexec (P2300) | 3 | 3 (Boost 全体の取得とビルド時間。stdexec は C++26 待ちの実験実装) | 4 | 3 (構造化は強いが依存と学習量が重い) |

**採用: A。** 理由は (1) 3 OS の I/O を 1 つの executor で扱え、named pipe (Windows) / Unix socket / UDP / TCP / timer / シグナルが同じ awaitable で書ける、(2) QUIC (ngtcp2 / quiche 系の I/O 非依存実装) や WebRTC (libdatachannel) を Asio の UDP socket で駆動するか、独自スレッドを持つ実装 (msquic) を `asio::post` で橋渡しするかを通信文書が選べる、(3) 学習量が多く AI が書くコードの誤りが少ない。弱点の「構造化並行性が既定でない」は §3.3 の自前の層と §3.4 のゲートで補う。io_uring は既定で使わない (Linux の性能が足りない計測が出たら `ASIO_HAS_IO_URING` を設定で入れる)。コルーチンの戻り型は `synergos::exec::task<T>` を `asio::awaitable<T>` の別名として L0 に定義し、型消去した独自 task 型 (F) は採らない。別名にしておけば、将来 Asio を替える場合も書換えは別名の定義と `synergos_exec` の実装に閉じる。採否は AQ1。

### 3.2 スレッド構成

| スレッド群 | 本数 (既定) | 載るもの | 規則 |
|---|---|---|---|
| ネットワーク executor | `min(4, hw)` 本で 1 つの `io_context` を回す | socket、timer、transport の状態機械、HTTP、IPC | 接続・session ごとに `strand` を 1 つ。状態は strand に閉じ、mutex を使わない |
| 制御 executor | 1 本の `io_context` | 設定、directory の更新、失効バンドル、job の管理、shutdown の調停 | ネットワークの詰まりで制御が止まらないよう分ける (transfer M08「制御 stream はデータで枯渇しない」の実行時版) |
| CPU pool | `hw − 1` (最低 1) | BLAKE3 / Bao / SHA-256 の計算、圧縮、署名検証の一括、CDC | 1 仕事 ≤ 4 MiB 単位に分割し、`co_await cpu.run(...)` で戻る。ネットワーク executor で大きな計算をしない |
| ファイル I/O pool | 4 (HDD を検出したら 2) | 耐久書込、fsync、rename、ディレクトリ走査、`.part` の読み書き | OS の非同期ファイル I/O (Windows の overlapped、Linux の io_uring) は使わない。3 OS で同じ意味 (fsync・rename の順序) を保つため。transfer M08「HDD では書込 1〜2 本」 |
| 子プロセス監視 | 必要時 | hook・変換器 (`spawn_child()`、security M12) | 環境を継承しない (NR-5)。締切で kill |

GUI・CLI はこの構成を持たない (IPC client だけ)。

### 3.3 キャンセル・逆圧・タイムアウト・RAII

- **task_scope (所有の木)**: すべてのタスクは 1 つの `task_scope` に属する。`scope.spawn(awaitable)` だけが起動手段で、scope の破棄・`close()` は (1) 子へキャンセルを送り、(2) 全子の終了を待つ。daemon の root scope → サービス scope → 接続 scope → stream scope の木になり、親が止まれば子孫が必ず止まる。子の例外は親へ集約し、握りつぶさない。
- **キャンセル**: Asio のキャンセルスロットを scope が束ね、`co_await` 点はすべてキャンセル可能にする。キャンセルは「その scope の中の I/O を中止し、後片付けを走らせる」で、後片付けの中の I/O には別の短い締切 (既定 2 秒) を与える。
- **締切**: 外部へ向かう `co_await` (socket・HTTP・子プロセス・Cernere / control への要求) は `with_deadline(steady_clock::time_point, op)` を通す。締切の無い外部待ちは lint で拒否する。時刻は単調時計だけ。壁時計は署名の `exp` 判定にだけ使う。
- **逆圧**: キューはすべて `bounded_channel<T>(capacity)`。送り手は満杯で待つ (データ経路)、または契約が定めた破棄をする (relay の背圧で破棄、SPEC-SY-relay-v2)。stream 窓・peer 単位・種別単位の予算 (NR-2、transfer M08) はこの channel と transport の窓の組で実現する。容量 0 や無限の channel は作れない (型で禁止)。
- **受付**: accept ループは「受けて、scope に 1 タスクを spawn する」だけ。ハンドシェイクは spawn 先で締切付きで行う。保留中ハンドシェイク数は scope の上限 (既定 64、transfer は 256。transfer Q18 で揃える) で、超えたら新規を拒否か retry に回す (NR-1)。
- **RAII**: socket・file handle・子プロセス・mmap・ロックはすべて所有型。所有型は scope より長生きしない (scope が close してから解放される順序をメンバ宣言順で保証)。生の `new` / `delete`、所有の無いポインタの保存、`std::thread::detach` は禁止。

### 3.4 並行性の契約と、レビュー指摘の構造的な防止

- 契約 SPEC-SY-arch-structured-concurrency (正本: 本書):

  > All asynchronous work in native Synergos executables runs as C++20 coroutines on the executors owned by `synergos_exec`. A task is started only through `task_scope::spawn`; every task has exactly one owning scope, and closing or destroying a scope cancels all of its descendants and awaits their completion before releasing resources the scope owns. `co_spawn` with `detached`, `std::thread::detach` and fire-and-forget callbacks are forbidden outside `synergos_exec`. No `co_await` may occur while a mutex, lock guard or OS lock is held; mutable state shared across tasks is owned by one strand and changed by messages. Every queue is a bounded channel with an explicit capacity and an explicit full policy (wait, or a contract-defined drop). Every await on an external party (network, child process, remote service) carries a monotonic deadline. Listening endpoints are exposed only as `acceptor.serve(scope, handler, limits)`: the acceptor only accepts and spawns `handler` into `scope`; handshakes run in those spawned tasks with a deadline, and `limits` bounds the number of pending handshakes. Coroutine parameters are owned values (owned buffers, strings, `shared_ptr<const T>`), never references, `string_view` or `span`. On shutdown, the root scope completes within 5 seconds or the process logs the still-running task names and exits non-zero.

- 2026-12-11 のレビューの 4 類型への対応:

| 指摘の類型 | Rust での形 | 構造的な防止 | 機械検査 |
|---|---|---|---|
| ロック保持中の await | `tokio::sync::Mutex` / `std::sync::Mutex` の guard を持ったまま `.await` | 共有状態は strand に閉じる (mutex を使わない)。やむを得ない同期 mutex は `sync_lock` 型だけにし、guard は「ロック中に実行する同期ラムダ」を受ける `sync_lock::with(fn)` の形でしか得られないようにする (ラムダはコルーチンにできない型制約を付ける)。それでも書ける抜け道 (標準の `lock_guard` を直接使う等) は lint で検出する | `scripts/gate/native-concurrency.mjs`: 同じブロック内の `*_guard` / `unique_lock` / `scoped_lock` と `co_await` の共存を拒否 |
| タスクリーク | `tokio::spawn` の JoinHandle を捨てる | `task_scope::spawn` 以外の起動手段が無い。scope の破棄で必ず join | 同ゲート: `detached`・`co_spawn(` (exec 外)・`.detach()` の出現を拒否 |
| 子タスクが止まらない | 親の終了が子へ伝わらない、select の片側が残る | scope の木。親の close で子孫にキャンセル。競争 (`select`) は `race(scope, a, b)` だけで、負けた側は必ずキャンセルして待つ | MN-04 (停止 5 秒) と、試験ビルドの「scope 破棄時に未終了タスクがあれば abort」 |
| accept 直列 | accept ループの中でハンドシェイクを await | accept ループの API が `acceptor.serve(scope, handler, limits)` で、handler は必ず spawn 先で走る | AT-SY-SEC-23 (半開き 1,000 本で正当 peer が 1 秒以内に認証) |

- 追加の規約: (1) コルーチンの引数に参照・`string_view`・`span` を取らない (呼び手の寿命を越えるため。値・所有型のバッファ・`shared_ptr<const T>` で受ける。lint で検出)。通信文書の Stream の `read` / `write` も span 引数をやめ、所有型のバッファ (L0 `byte_buffer`) に揃えた (通信文書側の改訂)。listen 側も通信文書は `acceptor.serve(scope, handler, limits)` の形を採り、これを規範とする。(2) コルーチン内で `this` を捕捉するラムダを spawn しない (所有者が scope より先に死ぬ)。(3) 例外は L0〜L2 では投げず `expected` で返す。L3 以上は I/O の失敗を `expected` に、プログラムの不変条件違反だけを例外 (→ scope が親へ伝え、プロセスは非ゼロ終了) にする。
- 担保手段: ローカル検証ゲート (lint)、ランタイム (試験ビルドの scope 検査)、多ノード試験。

## 4. GUI / UI の方針

### 4.1 現状

| 面 | 技術 | 規模 | daemon との接続 | 既存の決定 |
|---|---|---|---|---|
| `synergos-gui` | eframe / egui (Rust) | 約 1,200 行 | `synergos-ipc` | security M30 で `desktop/` workspace へ移し accesskit を外す。C++ desktop-gui の受入後に退役 (ai-game M26) |
| `synergos-tauri` | Tauri (Rust 外殻 約 530 行) + React | — | 外殻が `synergos-ipc` で接続 | ポーリングを IPC v2 `Subscribe` に置換 (transfer M26)。daemon 同梱の署名付き配布 (NR-AG-11) |
| `synergos-admin-ui` | Dioxus (wasm) | 約 2,800 行 | control の HTTP API | 拡張しない。運用画面は Curare API 上に 1 本化 (ai-game M26) |
| `ars-plugin-synergos` | Rust (Ars の plugin) | 約 190 行 | `synergos-ipc` | IPC v2 の利用者 `client_kind: plugin` (transfer §4.30) |

Ars 本体は Rust (`D:\LUDIARS\Ars` は Cargo workspace) で、プラグインは Ars のプロセスに入る。

### 4.2 比較

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| **A. UI は当面残す。C++ daemon とは IPC v2 + local broker だけで接続し、Tauri を主の面に寄せる。egui は parity 基準として残して退役、admin-ui は凍結、Ars プラグインは Rust の IPC client のまま** | 5 | 5 (UI の書き直しが 0。IPC v2 の client 実装が要るだけ) | 4 (UI の Rust 依存は残るが、サーバ成果物からは消える) | 5 (daemon の移行と UI の移行を切り離し、AG4 を S2 で満たせる) |
| B. 全 UI を C++ で作り直す (Qt 6 / Dear ImGui) | 3 | 1 (Tauri の React 資産を捨てる。Qt は LGPL の配布条件、ImGui はスクリーンリーダー非対応で ai-game の要件に反する) | 4 | 2 (目的に寄与しない作業が大きい) |
| C. React の画面を残し、外殻だけ C++ の webview ホスト (webview/webview 等) に替える | 3 | 3 (Tauri の updater・署名・トレイ相当を自作) | 4 (Rust を配布物から消せる) | 3 |
| D. UI を daemon に内蔵 (HTTP で Web UI を配信) | 4 | 3 | 2 (局所 IPC の境界に HTTP 面が増える。security の IPC capability・same-user の境界が弱まる) | 2 |

**採用: A (当面)。最終的な外殻は C か A の継続かを AQ2 で判断する。** 根拠: cpp-migration の「Existing CLI, native GUI, admin UI and Ars adapter remain acceptance surfaces」は受入面としての存続を求めるが、実装言語までは求めていない。UI を daemon と同時に作り直すと、daemon の受入失敗と UI の不具合が切り分けられない。React の画面はアクセシビリティを OS の webview から得られる (egui の accesskit 撤去で失う分を埋める。ai-game M26 の追加要件)。

### 4.3 UI 境界の契約

- 契約 SPEC-SY-arch-ui-boundary (正本: 本書):

  > User interfaces (desktop shell, CLI, Ars plugin, any future adapter) reach a native Synergos daemon only through the local IPC of SPEC-SY-native-local-transport, framed per SPEC-SY-native-framing, speaking SPEC-SY-ipc-v2 and authorized per SPEC-SY-ipc-capability; desktop shells and adapters go through SPEC-SY-local-broker. A UI may link only layer-L1 libraries of SPEC-SY-arch-layering (with the L0 `synergos_base` they require) and the client part of `synergos_local_ipc`; it never opens daemon state files, databases or object stores directly, and never receives secrets other than its own IPC capability. A UI shipped in a language other than C++ uses a codec checked against the same IPC golden vectors as the native daemon. The admin console reaches only the control HTTP API and gains no new features in the native migration. Removing a UI is allowed only after its replacement passes the same acceptance scenarios.

- 仕組み: IPC v2 の golden vector (`spec/vectors/ipc-v2/`) を Rust の `synergos-ipc` (UI と Ars プラグインが使う) と C++ の codec の両方で通す。Rust の `synergos-ipc` は UI 用の client codec として残し、daemon 側の Rust は退役する。Tauri の外殻は daemon を同梱して起動するだけで、daemon の内部を呼ばない。
- 移行順: (1) S2 で C++ daemon が IPC v1 と v2 の両方を受ける (局所 IPC は flag day の対象外。同一機内に peer の混在は生じない)。(2) Tauri と CLI を v2 に移す。(3) egui は v1 のまま parity 基準として残し、Tauri が egui の画面 (競合・設定・転送要求・取消) を満たした時点で退役 (ai-game M26、Q-A14)。(4) IPC v1 の受付は egui の退役と Ars プラグインの v2 移行の後に止める。
- 失敗時: v2 の client に欠陥があれば UI を v1 で動かし続ける (daemon は v1 を受ける)。
- 担保手段: ローカル検証ゲート (IPC vector の両言語での一致)、受入シナリオ (§6.3)。

## 5. 依存ライブラリの全体方針

### 5.1 現在と予定の依存

| 依存 | 用途 | 層 | ライセンス | 状態 | 選定の所有 |
|---|---|---|---|---|---|
| Lapilli::core (`lapilli::json`。LUDIARS 共通の C++ 基盤で、中身は nlohmann_json 3.11.3。Lorica を含む) | JSON (唯一の JSON ライブラリ。他の LUDIARS リポの C++ と同じ実装) | L1 | LUDIARS 自前 (Lapilli・Lorica) / MIT (nlohmann_json) | 既存 (`cmake/SynergosLapilli.cmake`)。yyjson → Boost.JSON の案から、LUDIARS 共通の実装に揃えて置き換えた | 本書 (SPEC-SY-json-codec)。基本実装の部品は Lapilli に置く |
| Monocypher 4.0.2 | Ed25519 / 署名封筒 | L2 | CC0-1.0 / BSD-2-Clause | 既存 (`synergos-net/native/trust`) | — |
| OpenSSL 3 (POSIX) / bcrypt (Windows) | SHA-256 (custody digest) | L6 | Apache-2.0 / OS | 既存 (`find_package`)。通信層のピン留め OpenSSL (3.5 LTS) と 2 版にならないよう S3 着手前に揃え方を決める (AQ12 = 通信文書 TQ2) | 通信文書 + 本書 |
| standalone Asio | 非同期実行 | L0 | BSL-1.0 | 予定 (S1) | 本書 (AQ1) |
| SQLite | `state.db`・`index.db` (transfer M04) | L5 | Public domain | 予定 (S2) | transfer |
| MessagePack codec | IPC / peer wire | L1 | 自前 (境界付き) か msgpack-c (BSL-1.0) | 予定 (S1) | 本書 (AQ10) |
| BLAKE3 (C 実装) | 内容同一性・multihash・Bao | L1 / L4 | CC0-1.0 / Apache-2.0 | 予定 | IPFS 文書 |
| CID / multibase / CAR | 内容形式 | L1 | 自前の見込み | 予定 | IPFS 文書 |
| QUIC 実装 | peer / relay | L3 | 候補により MIT / BSD-2 | 予定 | 通信文書 |
| TLS 1.3 実装 | TCP+TLS、QUIC の handshake、HTTP | L3 | 候補により Apache-2.0 / ISC / OS | 予定 | 通信文書 |
| WebSocket / WebTransport | 通信 | L3 | — | 予定 | 通信文書 |
| WebRTC DataChannel | 通信 | L3 | 候補 libdatachannel は MPL-2.0 | 予定 | 通信文書 (MPL は §5.2 の承認対象) |
| mDNS | LAN 発見 | L3 | — | 予定 | 通信文書 |
| zstd | wire 圧縮 (transfer D-T18) | L1 | BSD-3-Clause | 予定 | transfer |

### 5.1.1 JSON

- 契約 SPEC-SY-json-codec (正本: 本書):

  > Synergos native code parses and serializes JSON only through the L1 `synergos_codec` wrapper (`synergos/codec/json.hpp`), backed by the LUDIARS common C++ library Lapilli::core (`lapilli::json`, built on nlohmann_json 3.11.3), the same JSON implementation the other LUDIARS C++ code uses; no other JSON library is linked, and no other Synergos target includes Lapilli or nlohmann_json JSON headers directly. Parsing goes through `lapilli::json::parse_strict`: strict RFC 8259 with valid UTF-8, where comments, trailing commas, a byte order mark, NaN and Infinity, invalid UTF-8, unpaired surrogate escapes and numbers that overflow a double are rejected. Duplicate object keys, compared as bytes after unescaping, are rejected at any depth, because the tree would keep only one of them. Parsing time stays linear in the number of keys of an object. The integer literal `-0` is rejected unless the caller asks to read it as integer zero (JCS canonicalization does, per RFC 8785). Nesting deeper than the caller's limit (default 256) fails as too deep, distinct from invalid input, so callers keep their own error codes; size and element counts are bounded by the caller before parsing (SPEC-SY-decode-bounds). Integers within int64 or uint64 keep their exact value and larger ones are reals. Quoting escapes only the quotation mark, the reverse solidus and control characters, using `\b \t \n \f \r` and lower-case `\u00xx` otherwise, which matches RFC 8785 and serde_json; text that is not valid UTF-8 is never written.

- 仕組み: `Document::parse` は `lapilli::json::parse_strict` を呼ぶ (入れ子の上限だけを渡し、長さと要素数の上限は外す。呼び手が SPEC-SY-decode-bounds で先に切る)。重複キー・BOM・`-0` の拒否と、object のキーをハッシュで引いて線形時間で木を作るのは Lapilli 側 (LUDIARS/Lapilli `spec/feature/native-common.md`)。呼び手は `ParseError` (invalid / too_deep / duplicate_key) を自分のエラー型に写す (例: JCS は `jcs.duplicate_key`・`jcs.too_deep`)。正規形 (JCS) の書き出しは引き続き trust の `jcs.cpp` が持ち、引用だけを本 wrapper の `append_quoted` (= `lapilli::json::append_json_string`) に寄せる。UTF-8 の検証は `lapilli::text::is_valid_utf8`。
- 取り込み: `cmake/SynergosLapilli.cmake` が Lapilli を commit の archive で `FetchContent_Declare` (URL と `URL_HASH SHA256`、`SOURCE_SUBDIR native`) し、Lapilli が使う Lorica と nlohmann_json 3.11.3 も同じ形で先に宣言する (Lapilli 自身の git 取得を使わず、`FETCHCONTENT_FULLY_DISCONNECTED` でも構成できる)。作るのは `Lapilli::core` だけで、暗号・HTTP・one-shot・Lapilli の試験は切る。基本実装の部品 (JSON など) は Lapilli に足し、Synergos に別の実装を持ち込まない。
- 失敗時: 文書が読めなければ呼び手の「不正な入力」として拒否し、部分的な値を使わない。
- 担保手段: ctest `native.codec.json`、fuzz target `codec.json` (読めた文書の書き出しと読み直しが一致し、木に非有限の数が残らない)、既存の golden vector (`spec/vectors/`) と各 decoder の fuzz 再生がバイト単位で変わらないこと、`native.core.manifest_codec` の 100 万キーの入力が上限超過として時間内に拒まれること。Lapilli 側は `lapilli.json` の試験。

### 5.2 取り込みの規則

- 契約 SPEC-SY-arch-dependency-intake (正本: 本書):

  > A third-party native dependency enters the build only through `FetchContent_Declare` with an immutable URL (commit archive or release tarball) and `URL_HASH SHA256`, or through `find_package` of an operating-system component listed in the approvals file. Git branch or tag references, `GIT_TAG` without a full commit id, and downloads at configure time without a hash are forbidden. The build must succeed with `FETCHCONTENT_FULLY_DISCONNECTED=ON` from a populated source cache. Every dependency has a row in `deps-approvals.json` (SECURITY-M29) with name, version, URL, SHA-256, SPDX license, owning layer, the approving review and the date the version was published; versions published fewer than 7 days before approval are rejected. Allowed licenses are MIT, BSD-2-Clause, BSD-3-Clause, Apache-2.0, BSL-1.0, ISC, Zlib, CC0-1.0 and public domain; MPL-2.0 requires an explicit per-dependency approval kept as an unmodified separate library; GPL, LGPL and AGPL are forbidden in shipped native executables. Third-party sources are compiled without `synergos_native_options` and are not added to `praesidium.json`; every first-party native translation unit is. Build tools that a dependency's own build requires (for example Perl and NASM for OpenSSL) have their own approvals rows (name, version, source URL, SHA-256, license) and are never taken from an unpinned `PATH`. A dependency that needs such tools is prebuilt from the same pinned inputs into a prefix named by `SYNERGOS_DEPS_PREFIX`, with a manifest recording the inputs and tool versions; the review build consumes that prefix through `find_package` and does not run the tools itself. Adding, upgrading or removing a dependency or build tool happens in the same change as its approvals row.

- ゲート: `scripts/gate/native-deps.mjs` (新設、quality-gates) が全 `CMakeLists.txt` の `FetchContent_Declare` と `find_package` を読み、(1) URL_HASH の有無、(2) `deps-approvals.json` の行との一致 (URL・hash・版)、(3) ライセンスの許可表、(4) 第三者コードに `synergos_native_options` が掛かっていないこと、(5) 第一者の `.cpp` がすべて `praesidium.json` にあることを検査する。security M29 の `scripts/gate/supply-chain.mjs` が `cargo deny` を担うのに対し、本ゲートは C++ 側の同等物で、M29 の (4) 承認行・7 日規則を共有する。Rust の `deny.toml` は UI 用に残る crate (tauri 外殻・egui・ars-plugin・synergos-ipc) にだけ適用する。
- ビルド用の道具: OpenSSL のビルドには Perl と NASM (Windows) が要る。これらは `deps-approvals.json` に `kind: build-tool` の行で版・取得 URL・SHA-256 を記録し、審査ホストの `PATH` にたまたまある版を使わない。道具が要る依存は `SYNERGOS_DEPS_PREFIX` へ事前ビルドし (入力の hash と道具の版を prefix の manifest に残す)、審査のビルドはその prefix を `find_package` で使うだけにする。事前ビルドの手順は `scripts/deps/` (新設、quality-gates) に置き、同じ入力から同じ prefix が再現できることを S0 で 1 回記録する。
- 取得元のキャッシュ: 審査ホストとビルドホストは `FETCHCONTENT_BASE_DIR` を repo 外の共有キャッシュに向け、初回だけ取得する。進捗記録 (2026-10-25) の「pinned dependency headers and licenses were extracted only after both archive SHA256 checks, installed outside this checkout」の運用を正式化する。clean な取得からのビルドは S0 で 1 回記録する (現状は未実証)。
- 監査: 日次の advisory 確認 (security M29) の対象に C++ 依存を足す。C/C++ には `cargo audit` 相当の DB が無いため、`deps-approvals.json` の版を OSV (`ecosystem: GitHub/OSS-Fuzz` と各 upstream の advisory) と突き合わせるジョブを Excubitor か Concordia のタイマーで回し、Actio にタスクを起こす。マージは止めない。サーバ成果物から到達する High / Critical はリリースを止める (M29 と同じ)。
- `praesidium.json`: 現行は第一者の 46 単位を手で列挙している。新しい library を足す PR は同じ変更で単位を足す (ゲートで検査)。全体解析の予算超過 (進捗記録: 10 単位で `native.analysis-budget`、135 秒) を避けるため、第三者ヘッダ (TLS・QUIC・WebRTC。Asio は `synergos_exec` の例外を除く) を公開ヘッダに出さない規則 (SPEC-SY-arch-layering) を守り、翻訳単位あたりの include 量を抑える。

### 5.3 ビルド時間とメモリ

- 経緯: Rust では Windows の審査ホストでコンパイラのプロセス資源が尽き、`.cargo/config.toml` を `jobs = 1` にした。それでも review 3182 は workspace のコンパイルで 30 分の枠を越えた (cpp-migration「Review correction」)。C++ の `verify.cmd` は `--parallel 4` で、依存が軽い今は問題が無いが、QUIC / TLS / WebRTC を足すと同じ問題が起きうる。
- 方針: (1) 第三者依存は 1 回だけビルドしてキャッシュする。`build-native/_deps` を審査の間で保持できない場合に備え、`SYNERGOS_DEPS_PREFIX` (事前ビルド済みの依存を `find_package` で使う経路) を S1 で用意し、その事前ビルドも URL + SHA-256 と同じ承認行から作る。(2) `task<T>` が `asio::awaitable<T>` の別名なので、コルーチンを宣言する L3 以上の翻訳単位はすべて Asio のヘッダを読む (L0 `synergos_exec` の公開ヘッダ経由)。したがって Asio の include 自体は減らせない前提で、費用を次で抑える。(a) `synergos_exec` の公開ヘッダは `asio/awaitable.hpp` と最小限の宣言だけを include し、socket・ssl・io_context の実装ヘッダは `.cpp` に閉じる。(b) `ASIO_SEPARATE_COMPILATION` で Asio の実装を 1 つの翻訳単位にまとめる。(c) Asio を読まない L1 / L2 (codec・信頼) を全体の翻訳単位数の大半に保ち、fuzz と vector の build を軽くする。(d) TLS / QUIC / WebRTC のヘッダは公開ヘッダに出さない (こちらは厳格に守れ、翻訳単位あたりのメモリの主因になりうる)。どの対策が効くかは S1・S4 の計測で確かめる。(3) unity build は使わない (1 翻訳単位のメモリが跳ね、Praesidium の単位解析とも合わない)。(4) 並列度は `verify.cmd` の `--parallel` を `SYNERGOS_BUILD_JOBS` (既定 4) で上書き可能にする。
- 計測: `scripts/measure-build-memory.py` で clean build と増分 build のピーク private bytes・プロセス木の RSS・時間を S0・S1・S4 の各フェーズの最初と最後に記録する (`docs/performance.md` の「ビルド」節。transfer M31 の計測と同じ場所)。予算 (AG7) を超えたら、まず並列度を下げ、次に依存の事前ビルドへ移す。予算の値は AQ5。

## 6. 移行計画

### 6.1 Rust の機能ファミリーと C++ の行き先

| Rust (crate / module) | 規模の目安 | C++ の行き先 (層 / target) | 契約 | フェーズ |
|---|---|---|---|---|
| synergos-ipc `transport.rs` | — | L1 `synergos_ipc_native` (既存) | SPEC-SY-native-framing | 済 (frame) |
| synergos-ipc `command.rs`・`response.rs`・`event.rs` | 約 1,500 行 | L1 `synergos_ipc_native` (v1 互換と v2) | SPEC-SY-ipc-v2、SPEC-SY-ipc-capability | S2 |
| synergos-ipc `client.rs` | — | L3 `synergos_local_ipc` client (既存) / UI 用 Rust client は残す | SPEC-SY-native-local-transport、SPEC-SY-arch-ui-boundary | 済 (client) / S2 |
| synergos-core `ipc_server.rs` | 大 | L6 `synergos_ipc_server` | SPEC-SY-ipc-v2、SPEC-SY-ipc-capability | S2 |
| synergos-core `daemon.rs`・`main.rs`・`event_bus.rs` | 大 | L7 `synergos-node` (配線)、L0 `synergos_exec` (scope)、L6 (イベント配信は `Subscribe`) | SPEC-SY-arch-structured-concurrency、NR-AG-5〜8 | S2 |
| synergos-core `cli*.rs` | — | L7 `synergos` CLI | SPEC-SY-arch-ui-boundary | S2 |
| synergos-core `project.rs` (`projects.json`) | — | L5 `synergos_sync` | NR-AG-9 | S2 |
| synergos-core `manifest.rs`・`version_state.rs` | — | L1 `synergos_version_native` (codec 既存) + L5 | SPEC-SY-native-metadata、SPEC-SY-manifest-v2、SPEC-SY-format-skew | 済 (codec) / S2 (取込) / S5 (format 2 書込) |
| synergos-core `history/` | 11 ファイル | L4 blockstore (objects) + L5 (保持・displaced・GC) | SPEC-SY-retention-lock、SPEC-SY-displaced-preimage、SPEC-SY-object-model | S2 (読取専用の取込) / S5 / S7 |
| synergos-core `checkout.rs`・`restore.rs`・`worktree_status.rs` | — | L5 (worktree-apply)、L4 local index | SPEC-SY-worktree-apply、SPEC-SY-local-index、SPEC-SY-path-policy | S2 (local) / S5 |
| synergos-core `conflict/`・`presence/` | — | L5 | SPEC-SY-object-model (競合)、SPEC-SY-node-card (Presence) | S5 / S4 |
| synergos-core `exchange/`・`catalog_sync.rs` | 大 | L4 (TXF2 / Bitswap 相当の状態機械) + L5 (replication stream) | SPEC-SY-txf2、SPEC-SY-replication-stream、IPFS 文書の Bitswap 相当 | S4 |
| synergos-core `content_http/` | 11 ファイル | **移植しない** (IPFS 文書の変更提案 P4、`redesign-cpp-overview.md` B10)。Rust adapter は凍結し、C++ では custody v2 (SPEC-SY-custody-transfer-v2、SPEC-SY-object-get) と CAR が置き換える。検証の不変条件は SPEC-SY-ipfs-block-exchange と SPEC-SY-ipfs-car に引き継ぐ | SPEC-SY-content-http (凍結) | — |
| synergos-core `hooks/` | 4 ファイル | L5 (sandbox 起動) + L0 `spawn_child()` | SPEC-SY-sandbox-profile | S5 |
| synergos-core `peer_*.rs`・`invite_token.rs`・`control_heartbeat.rs` | — | L3 (HLO2・受付) + L5 (bootstrap) + L6 (heartbeat client) | SPEC-SY-hlo2-session-binding、SPEC-SY-invite-v2、SPEC-SY-node-enrollment、SPEC-SY-directory | S4 / S6 |
| synergos-net `quic/` | 3 ファイル | L3 `synergos_transport` (QUIC) | SPEC-SY-peer-wire、通信文書 | S4 |
| synergos-net `transfer/` | — | L4 | SPEC-SY-txf2 | S4 |
| synergos-net `gossip/` | 4 ファイル | L5 (replication stream の Head 伝播) | SPEC-SY-replication-stream | S6 |
| synergos-net `dht/` | 5 ファイル | **移植しない** | transfer M10 | — |
| synergos-net `content/` (bitswap・chunker・block) | 6 ファイル | 旧形式は移植しない。IPFS 形式のブロック交換を TXF2 の上に L4 で作り直す (BSW1 は復活させない、overview B1) | SPEC-SY-ipfs-block-exchange | S4 |
| synergos-net `conduit/`・`promotion.rs` | — | 移植しない (死に設定、transfer M08)。NAT 判定は L3 の経路確立に置換 | SPEC-SY-node-roles (測定した到達性) | — / S6 |
| synergos-net `mesh/` (STUN)・`mesh_ip.rs` | — | L3 (通信文書の NAT 越え) | 通信文書、transfer M11 | S6 |
| synergos-net `relay/` (client) | — | L3 | SPEC-SY-relay-v2、SPEC-SY-relay-auth | S6 |
| synergos-net `tunnel/` (cloudflared 制御) | — | 移植は通信文書の判断 (Tailscale 前提の運用では不要)。残すなら L6 + `spawn_child()` | 通信文書 | S6 |
| synergos-net `catalog/`・`chain/` | 6 ファイル | L5 (object model の ref と changeset に吸収) | SPEC-SY-object-model、SPEC-SY-ref-sync | S5 |
| synergos-net `identity.rs` | — | L2 (鍵) + OS 鍵保管 (DPAPI / Keychain / libsecret) | SPEC-SY-node-enrollment、NR-AG-6 | S2 (読込) / S4 |
| synergos-net `config.rs` | — | L0 設定解決器 (1 つ) | NR-AG-7 | S2 |
| synergos-relay `server.rs` | 約 330 行 | L7 `synergos-node` relay mode (C++ だけ) | SPEC-SY-relay-v2 | S6 |
| synergos-control (`api/`・`auth.rs`・`store/`・`reconcile.rs`・`cloudflare/`) | 約 3,200 行 | L6 `synergos_control_api` + L7 `synergos-control`。会員・名簿の発行は移さない | SPEC-SY-directory、SPEC-SY-revocation-bundle、SPEC-SY-control-admin-auth | S3 |
| synergos-custody (`handlers.rs`・`store.rs`・`signature.rs`・`durable_file.rs`) | 約 880 行 | L6 `synergos_custody_native` (部品は既存) + L7 `synergos-custody` | SPEC-SY-opaque-custody、-custody-receipt-v2、-custody-capability-v2、-custody-transfer-v2、-custody-journal | S3 |
| synergos-gui / synergos-tauri / synergos-admin-ui / ars-plugin-synergos | — | 移植しない (§4) | SPEC-SY-arch-ui-boundary | S2 (v2 接続) / S8 (egui 退役) |

### 6.2 統合フェーズ表

security / transfer / ai-game のフェーズ名はそのまま残し、本書の S 番号はそれらを並べた 1 本の順序を示す。通信文書 (XP0〜XP5) と IPFS 文書 (IPFS-M01〜M08) のフェーズの対応は `redesign-cpp-overview.md` §3 で確定した。S0 = XP0 と IPFS の契約・vector、S1 = IPFS-M01〜M03 の codec、S3 の前 = XP1a (transport 抽象と TCP+TLS。TLS のピン留めを含む)、S4 = XP1b (QUIC と HLO2)・XP2 と IPFS-M04〜M07、S6 = XP3〜XP5 と CAR のオフライン seeding。overview §3 の XP1 は通信文書で XP1a / XP1b に分けた。

| S | 内容 | 既存フェーズとの対応 | 依存 | 並行に割れる単位 (PR) |
|---|---|---|---|---|
| **S0** 文書・ゲート | 3 文書 (本書・通信・IPFS) の取込。`native-layers.mjs`・`native-concurrency.mjs`・`native-deps.mjs`・`deps-approvals.json` の C++ 行・`spec/data/native-layers.json`。`verify.cmd` の拡張 (§7.5)。clean 取得ビルドとビルドメモリの基準記録。cpp-migration の改訂 (§8) は 3 テーマの改訂と 1 回にまとめる | security P0、transfer T0、ai-game A0 | Revisor #257 (`scripts/verify.cmd` を含む) のマージ | ゲート 3 本は互いに独立 (3 PR)。文書は 1 PR |
| **S1** 基盤と codec | L0 `synergos_base`・`synergos_exec` (Asio、scope、channel、deadline、pool)。L1 MessagePack・JCS の移動・IPC v2 型・CID / multihash / CAR codec (IPFS 文書) と golden vector・fuzz 登録。path policy (Revisor #257) の取込 | security P1 の残り、IPFS 文書の codec フェーズ | S0 | base / exec / msgpack / cid-car / ipc-v2 型 は独立 (5 PR)。exec は base の後 |
| **S2** ローカル専用 daemon | `synergos-node` (member mode、ネットワーク無し)、IPC server (v1 + v2、IPC capability)、単一インスタンス・設定・サービス登録、`projects.json`、manifest format 1 の読取と local index、blockstore (`.synergos/objects/`) と単一の耐久書込、既存データの取込 (§6.5)、CLI。同一機内の daemon 間ローカル転送は HLO2 と会員資格ゲートを通すので S4 に置く (`redesign-cpp-overview.md` B3) | transfer T2 の M02・M04・M05・M26 の local 部分、ai-game A3 の局所部分、security M11・M13 の局所部分 | S1 | IPC server / 取込 / blockstore / local index / CLI / サービス登録 (6 PR)。IPC server が先 |
| **S3** custody と control | `synergos-custody` (custody v2、ジャーナル配線、transaction: `native-custody-transaction.md`)、`synergos-control` (directory、失効バンドル、事件 API、Cernere 中継。directory の応答に `site_beacon_key{kid, key, exp}` を足す: 通信文書の変更提案 P3)、`synergos_http` (XP1a の TCP+TLS の上) | security P3、transfer T2 の custody 部分 (M14・M15) | S1、XP1a。着手前に AQ12 (OpenSSL の揃え方、通信文書 TQ2) を決める。会員・enrollment 部分は Cernere の SPEC-CR-membership-issuer / -node-roster | custody と control は独立。http は両方の前 |
| **S4** peer データプレーン (flag day) | XP1b (L3 QUIC と HLO2 session・受付・会員資格ゲート)、XP2 (TCP+TLS の peer 利用・LAN (mDNS)・同一機内の peer 転送)、peer wire v2、TXF2 / Bitswap 相当、replication stream の基本、hook sandbox。**組織ごとの flag day** | security P4、transfer T2 の peer 部分、通信文書の XP1b・XP2、IPFS-M04〜M07 | S2、S3、Cernere の提供 | transport 実装ごと (QUIC / TCP+TLS / mDNS) と、HLO2・peer wire・TXF2 は独立。統合 PR は最後に 1 本 |
| **S5** オブジェクトモデル | object model・ref-sync・commit-ipc・worktree-apply・lock cache・view・墓標・format skew・legacy import | ai-game A3 | S4 (同じ flag day に載せる場合は S4 と同時に受入) | 機構ごとに独立 (ai-game の M 単位) |
| **S6** トポロジ | directory、relay v2 (C++ だけ)、NAT 越え、seed の配備、WebSocket / WebTransport / WebRTC DataChannel | transfer T3、通信文書の第 2 段 | S4、Cernere の名簿 | relay / NAT / 各 transport は独立 |
| **S7** データ保護と配置 | 保持ロック・GC・不変複製・封筒暗号・crypto-shred・custody 複製・edge・`sync_mode` | security P5、transfer T4、ai-game A4 の一部 | S3、S6 | 機構ごと |
| **S8** チャンク層・検知・退役 | chunk-store、range plan、検知ジョブ、署名付き成果物、DCC 連携、egui 撤去・IPC v1 停止・format 1 書込の退役、Rust workspace のサーバ部分の削除 | transfer T5、security P6、ai-game A4 / A5 | S7、completion gate | 機構ごと |

S2 は既存フェーズ表に無い本書の追加で、目的は (1) UI・CLI・Ars プラグインの接続と既存データの取込を、peer の flag day と切り離して先に受け入れること、(2) 非同期実行の土台と IPC v2 を、ネットワークの無い条件で固めることである。S2 の daemon は peer 接続を持たないので、同じ組織の他ノードが Rust のままでも混在にはならない。ただし Rust daemon と C++ daemon を同じ作業ツリーで同時に動かさない (単一インスタンスの検査は両者で別のため、S2 の C++ daemon は Rust daemon の IPC endpoint と lock を検出したら起動を拒否する)。S2 を利用者の実プロジェクトで使ってよいか (試験用プロジェクトに限るか) は AQ6。

### 6.3 各フェーズの受入条件

| S | 受入条件 (すべて `verify.cmd` 上の ctest か、記録された手動の受入) |
|---|---|
| S0 | 新ゲート 3 本がそれぞれ、違反を仕込んだ fixture で赤・現行 tree で緑 (ゲートの自己試験、AT-SY-SEC-21 の形)。clean 取得ビルドの記録 1 件とビルドメモリの基準 |
| S1 | 全 codec の golden vector 一致 (Rust 実装または独立実装で生成したもの。実装自身で生成した vector だけでは不可)。新 decoder の fuzz 登録と 30 秒 fuzz で crash 0 (AT-SY-SEC-22)。`task_scope` の試験: 1 万タスクの spawn / cancel で leak 0、締切の発火、channel の満杯で送り手が待つ |
| S2 | 既存の CLI・Tauri (v2 に移行後)・Ars プラグイン (v1) で、試験プロジェクトの status・publish (local)・restore・history を C++ daemon に対して実行。100 万項目の Status がフレーム分割で返り、長い操作の `JobStarted` ≤ 100 ms (transfer M26)。§6.5 の取込試験。二重起動拒否・設定不在で非ゼロ終了。停止 5 秒 (AG3)。AT-SY-SEC-05・-16・-26・-34 |
| S3 | security §5.1 P3 の検証 (AT-SY-SEC-07・-08・-14・-18・-25・-29・-39・-40 など) と transfer の custody 試験。Cernere 未提供の項目は「未検証」と記録し、代替の発行者を置かない |
| S4 | security P4 の多ノード攻撃試験 (AT-SY-SEC-01〜05、09、12、13、15、16、23、34)、transfer T2 の TG 計測が Rust ベースライン以上 (SPEC-SY-transfer-budget)、通信文書・IPFS 文書の受入。flag day 後の巻き戻し試験 (transfer §6.2 試験 29) |
| S5 | ai-game §6.1 のワークフロー受入シナリオと S 番号の追加条件 |
| S6 | transfer T3 の TG-08〜TG-11、relay の AT-SY-SEC-09・-41、各 transport の到達試験 (通信文書) |
| S7 / S8 | security P5 / P6、transfer T4 / T5、ai-game A4 / A5 の各受入。cpp-migration の Completion gate の全項目 |

### 6.4 flag day とロールバック

- 契約 SPEC-SY-arch-cutover (正本: 本書):

  > Within one organization, peer traffic is served either entirely by the legacy Rust runtime or entirely by the native runtime; the native node rejects `synergos/1` at ALPN and the legacy node is never given `synergos/2` (security D-22). The cutover is scheduled per organization in `spec/operations.md` and happens once, together with the transfer and object-model changes that share it. A native daemon without peer networking (phase S2) may run before the cutover but refuses to start while a legacy daemon holds the same state directory or IPC endpoint. On first start the native runtime imports existing data additively: legacy files (`.synergos/manifest.json`, `state.json`, `projects.json`, history stores, custody flat layout, `control-store.json`) are read and never modified or deleted; each import step is idempotent, writes an import record, and has a `--dry-run` that reports the planned changes. Rolling back before cutover means stopping the native daemon; rolling back after cutover follows the rollback window of the transfer design (default 30 days), during which the native runtime keeps the downgrade exports current. The legacy runtime's build inputs (Cargo workspace and lockfile) stay buildable until every organization's rollback window has closed.

- 巻き戻しの段階:

| 時点 | 戻し方 | 残るもの |
|---|---|---|
| S2 (flag day 前、ローカルだけ) | C++ daemon を止め、Rust daemon を起動する | C++ が作った `state.db`・`index.db`・`.synergos/objects/` は残るが Rust は読まない。旧ファイルは無変更なので Rust はそのまま動く |
| S3 (custody / control) | security §5.1 P3 のロールバック (custody の v1 互換、control-store の読取専用保持) | — |
| S4 flag day 前 | その組織を M34 の設定付きで Rust 実行時に留める | — |
| S4 flag day 後 30 日以内 | transfer §5.3 (manifest downgrade・state.json の書き出し・履歴の書き出し・custody export-v1) | 期間内に書いたデータは Rust から読める |
| 30 日以後 | 巻き戻し不可 (neco の判断、transfer Q22) | — |

- Rust の build 入力の保持: Cargo workspace と lockfile は、全組織の巻き戻し期間が閉じるまで削除しない (S8 の最後)。その間 Rust の審査ケースは廃止済み (f1c0e88) なので、巻き戻しの build は「記録済みの最終リリース成果物」を使う。成果物の署名と保管は security M31。最終リリース成果物が無い間に巻き戻しが必要になった場合の build 手順は `spec/operations.md` に書く (S0)。

### 6.5 データ移行

| データ | 現在の置き場と形式 | C++ での扱い | 正本の設計 |
|---|---|---|---|
| `.synergos/manifest.json` | format 1 (`path → u64 + size + CRC32`) | 永久に読める。flag day 後の書込は format 2 (`min_fleet_version` に従う) | transfer M03、ai-game SPEC-SY-format-skew |
| `.synergos/state.json` (観測高水位) | JSON | 初回起動で `state.db` を作る (max(state.json, manifest の版))。巻き戻し期間は `state.json` へ書き出し続ける | transfer §5.2・§5.3 |
| 履歴 (`<history root>/<blake3(project_id)>/objects/…`、`.meta.json`、`index.json`) | 平坦な object 置き場 | 読取専用の第 2 の object 置き場としてマウント。同 volume ならハードリンクで取込。refs は `state.db` へ。Bao は遅延生成。IPFS 形式の CID は BLAKE3 の multihash で引けるので、旧 object を再ハッシュせずに CID を付与できる (IPFS 文書で確認、§9) | transfer §5.2、ai-game SPEC-SY-legacy-import |
| `projects.json` | JSON | 耐久書込で前世代を残す。読込失敗は safe mode | NR-AG-9 |
| custody の実体 (平坦な `sha256(opaqueObjectId)` 配置) | ファイル + v1 受領証 | C++ custody が読取専用で引き継ぎ、新規は `org/<org>/<shard>/<key>`。v1 受領証は検証専用 (≤ 30 日) | security §5.2、transfer §5.2 |
| custody ジャーナル | native 既存 (JSONL) | そのまま | SPEC-SY-native-custody-journal |
| `control-store.json` | JSON | Cernere の名簿へ再 enrollment。JSON は読取専用で保持 | security §5.2 |
| ノードの identity 鍵 | ファイル (`identity.rs`) | OS 鍵保管へ移す。移した後もファイルは消さず、`doctor` が警告する (消すのは利用者の操作) | NR-AG-6、SPEC-SY-node-enrollment |

取込は `synergos migrate local --dry-run` で計画を表示し、実行時は `<state_dir>/import/<timestamp>.json` に記録する。取込試験は「旧配置と新配置から読んだ全 object の byte 一致」「旧ファイルの mtime と内容が不変」「2 回目の実行が no-op」の 3 点 (AG5)。

### 6.6 並行開発の分割

- 1 PR = 1 library の 1 機能 + その ctest + vector / fuzz 登録 + `praesidium.json` の行 + 依存なら承認行。複数 library にまたがる配線は L7 の composition root だけを変える別 PR にする。
- セッションの割り方 (同時に走らせてよい組):

| 系列 | 担当範囲 (ドメイン) | 他系列との接点 |
|---|---|---|
| α 基盤 | L0 `synergos_base`・`synergos_exec` (mesh-core)。`result<T>` と `task<T>` の定義が最初 | 全系列が使う。S1 の最初に API だけ確定させ (ヘッダと試験)、実装は後追いでよい |
| β codec | L1 msgpack・IPC v2 型・CID / CAR (network-transport、mesh-core) | IPFS 文書、IPC vector |
| γ 通信 | L3 transport 抽象と各実装 (network-transport) | 通信文書。transport 抽象のヘッダは α の後すぐに確定し、シミュレーション transport を先に作ると δ・ε が実網なしで進める |
| δ 内容 | L4 blockstore・DAG・stream・Bitswap 相当 / TXF2 (mesh-core) | IPFS 文書、transfer |
| ε 同期とサービス | L5・L6 IPC server・job・取込 (mesh-core) | ai-game、UI |
| ζ custody / control | L6 custody・control (opaque-custody、control-plane) | security P3、Cernere |
| η 検証基盤 | ゲート・verify.cmd・多ノード試験の harness (quality-gates) | 全系列 |

- 衝突を避ける規則: 共有ファイル (`CMakeLists.txt` のルート、`praesidium.json`、`fuzz/registry.json`、`spec/contracts/registry.json`) は追記だけで、並べ替えない。`registry.json` は手で編集せず `contract-registry.mjs --write` で再生成する (進捗記録の衝突修復の教訓)。各系列は自分のドメインの `native/` の下だけを編集する。
- 依存の順: α のヘッダ → (β, γ の抽象) → (δ, ε, ζ) → 統合。α の実装が遅れても、ヘッダと最小実装 (単一スレッド) があれば他系列は進める。

## 7. 検証基盤

### 7.1 ctest の構成

| ラベル | 内容 | `verify.cmd` での扱い |
|---|---|---|
| `unit` | library 単位の試験 | 常に実行 |
| `vector` | golden vector (`spec/vectors/`) の一致 | 常に実行 |
| `fuzz.replay` | fuzz 種入力の再生 (既存 `fuzz.replay.<decoder_id>`) | 常に実行 |
| `local` | daemon を起動する単一機の試験 (IPC、取込、停止) | 常に実行 (S2 以降) |
| `multinode` | §7.4 の多プロセス試験 | `verify-full` だけ |
| `bench` | SPEC-SY-transfer-budget の計測 | `verify-full` だけ |

既存の試験名 (`native.trust`、`native.ipc.framing` など) は残し、ラベルを足す。

### 7.2 fuzz

- 新しい decoder (MessagePack、IPC v2、CID / multihash、CAR、UnixFS / DAG ノード、peer wire の各 frame、HLO2、HTTP の要求行とヘッダ、mDNS の応答) はすべて `fuzz/registry.json` に行を足し、`fuzz-registry.mjs` の検査を通す (SPEC-SY-decode-bounds、security M23)。`max_len` と `max_items` は契約の上限と同じ値。
- 通常の審査は種入力の再生だけ。30 秒の fuzz は S1・S4 の受入と、日次のタイマー (Excubitor / Concordia) で回す (`scripts/gate/fuzz-run.mjs`)。Windows の MSVC ASan + libFuzzer の構成は既存 (`SYNERGOS_FUZZ`)。

### 7.3 golden vector

- vector は「実装とは独立に作る」(進捗記録の journal の例: Node の標準 SHA-256 で生成)。IPFS 形式の vector は、IPFS 文書が既存の公開仕様の例 (multiformats の試験データ) と、Node / Rust の独立実装から作る。生成手順は vector の横に置く。
- IPC v2 の vector は Rust (`synergos-ipc`、UI 側) と C++ の両方で通す (SPEC-SY-arch-ui-boundary)。

### 7.4 多ノード統合試験

| ID | 試験 | 確かめる場所 |
|---|---|---|
| MN-01 | 決定的シミュレーション transport 上で 2〜16 ノード。遅延・損失・帯域・NAT の型・分断を seed 付きで再現 | Windows (ctest `multinode`)。同じ seed で同じ結果になること自体を試験する |
| MN-02 | 同一機内で N 個の `synergos-node` を別 state dir・loopback の実 socket (QUIC・TCP+TLS・ローカル転送) で動かす | Windows |
| MN-03 | LAN (mDNS) の発見 | Windows では loopback の multicast で部分的に。実 LAN は 2 台の実機 (記録された手動受入) |
| MN-04 | 停止・再起動・kill の注入 (AG3、AT-SY-SEC-16) | Windows と Linux |
| MN-05 | NAT 行列と relay (transfer T3) | Linux の network namespace + `tc netem`。Windows 上の WSL2 で行えるかは AQ4 |
| MN-06 | WebRTC / WebTransport のブラウザ側との接続 | 通信文書が決める (headless ブラウザを使う場合は審査ホストの依存になる) |
| MN-07 | 3 OS の実行時同等 (パス・ファイル同期・鍵保管・サービス登録) | Linux と macOS の実機または CI ホスト。無い間は「未検証」 |

- 契約 SPEC-SY-arch-evidence (正本: 本書):

  > Every acceptance record for a native phase states, per test family (unit, vector, fuzz replay, local, multinode, bench, manual), the operating systems and compiler versions it actually ran on, the commit, and the result. A test family not executed on Linux or macOS is recorded as "unverified" for that platform and does not count toward the completion gate of `spec/plan/cpp-migration.md`. Compilation, registration of a test, or execution on Windows alone is never reported as Linux or macOS runtime evidence. External prerequisites that are unavailable (Cernere endpoints, cloud storage, a second physical machine) are recorded as unverified with the missing prerequisite named, never replaced by a substitute issuer or a fake service.

### 7.5 `scripts/verify.cmd` の拡張案

現行 (52fcfee): CMake configure → build (`--parallel 4`) → ctest (全件、600 秒) → Node の試験 → contract-registry・fuzz-registry・no-direct-sign。拡張は次のとおり (S0 で 1 PR)。

1. 依存キャッシュ: `FETCHCONTENT_BASE_DIR` を環境変数 `SYNERGOS_FETCH_CACHE` から渡す。設定されていれば `FETCHCONTENT_FULLY_DISCONNECTED=ON` も付ける。
2. 並列度: `--parallel %SYNERGOS_BUILD_JOBS%` (既定 4)。
3. ctest: `-LE "multinode|bench"` で常用分だけ。`--timeout 600` は維持。
4. ゲート: `native-layers.mjs`・`native-concurrency.mjs`・`native-deps.mjs` を既存ゲートの後に追加。
5. `scripts/verify-full.cmd` (新設): verify の全部 + `ctest -L multinode` + `-L bench` + fuzz の 30 秒実行。審査の必須ケースにはせず、フェーズ受入と日次タイマーで使う。
6. POSIX 用の `scripts/verify.sh` (同じ手順) を足し、Linux / macOS のホストが用意できた時点で Revisor のケースに登録する。登録だけでは合格の証拠にしない (cpp-migration「Registration alone does not prove they passed」)。

## 8. 改訂案 (`spec/plan/cpp-migration.md` の Compatibility contracts 他)

本書は cpp-migration を編集しない。security §3.22・transfer §4.31・ai-game §4.27 の改訂と同じ 1 回の提出にまとめる前提で、本書由来の差分を示す。

| 現在の行 | 改訂案 |
|---|---|
| 「Architecture and domain ownership」節の `Use C++20, exception-safe RAII, explicit resource ownership, and CMake.` | 末尾に「Library layering per SPEC-SY-arch-layering; asynchronous work per SPEC-SY-arch-structured-concurrency (standalone Asio with C++20 coroutines, owned task scopes, bounded channels, deadlines).」を加える |
| 同節 `Keep existing module boundaries: network-transport (net, relay, IPC), mesh-core (...), ...` | 変えない。本書 §2.2 の置き場はこの境界に従う。chunk-store の新設は transfer の提案に従う |
| (新規) Dependencies | 「Third-party native dependencies per SPEC-SY-arch-dependency-intake (immutable URL with SHA-256, offline-reproducible, approvals row, license allow-list).」 |
| `Local IPC authorization: same-user checks, no network-exposed pipe/socket.` | 後ろに「User interfaces reach the daemon only per SPEC-SY-arch-ui-boundary.」を加える |
| `Existing CLI, native GUI, admin UI and Ars adapter remain acceptance surfaces.` | 「native GUI」を「the desktop shell (Tauri until AQ2 is decided)」に改める案。security 側の「C++ desktop-gui」への改訂案と衝突するため、AQ2 の回答で一方に揃える |
| 「Implementation and verification order」手順 1〜6 | 手順 1 (PR71 / PR72) は完了済みとして注記し、手順 2〜6 を本書 §6.2 の S0〜S8 に置き換える (各手順の内容は S に含まれる: 2→S1、3→S2・S5、4→S3・S4・S6、5→S2 の UI 接続と S8、6→各 S の受入) |
| 「Review correction」節の Rust の compile / 実行の分割 | 「Rust test cases were retired (f1c0e88); the review case is `scripts/verify.cmd` (CMake build, ctest, Node gates) extended per §7.5 of redesign-cpp-architecture.」を追記する。旧文は履歴として残す |
| 「Completion gate」 | 「Acceptance evidence per SPEC-SY-arch-evidence; data import per SPEC-SY-arch-cutover; legacy build inputs retained until every rollback window closes.」を加える |

## 9. 他 2 文書との境界

前版の論点のうち、Bitswap 相当と TXF2 (B1)、実行器 (B2)、同一機内の転送 (B3)、frame の大きさ (B4)、codec の置き場 (B6)、ライセンスの問いの統合 (B7)、Bao の実装 (B9)、旧 content-http (B10) は `spec/plan/redesign-cpp-overview.md` §2 で閉じた。HLO2 の carrier ごとの束縛は通信文書の SPEC-SY-transport-session-profiles、CID と object model の id・UnixFS と Bao・blockstore と chunk-store の境界は IPFS 文書 (CID36、`sy-unixfs-v1`、SPEC-SY-chunk-store の維持) で決着した。本書の側に残る論点は次だけである。

| 項目 | 本書の立場 | 調整先 |
|---|---|---|
| 公開 API の形 | Stream の `read` / `write` と listen は所有型のバッファと `acceptor.serve(scope, handler, limits)` に揃える (§3.4 規約 (1))。戻り型は `synergos::exec::task<T>`・`synergos::result<T>` | 通信文書 (改訂済みの確認) |
| OpenSSL の揃え方 | S3 着手前に決める (AQ12 = TQ2、overview B8) | 通信文書 + neco |
| エラー符号の値 | 全 carrier で同じ値に写像する (overview B5)。値は security Q-SY-1 と通信文書 TQ7 | security + 通信文書 |
| CAR の custody 利用 | CAR は冷蔵保管への書き出しとオフライン seeding に使う (IPFS 文書)。custody の一括受付 (SPEC-SY-custody-batch-admission) やサイト bundle (security M28) にも使うかは未決 | IPFS 文書 + security |
| `site_beacon_key` | directory に足す変更 (通信文書 P3) は S3 の control の作業に入れる (§6.2) | 通信文書 + transfer (SPEC-SY-directory の正本) |

## 10. 未決事項と判断者

| ID | 問い | 既定案 | 判断者 |
|---|---|---|---|
| AQ1 (決定済み 2026-12-13: 推奨案を採る。`redesign-cpp-overview.md` §0.1) | 非同期実行に standalone Asio + C++20 coroutine を採るか | 採る (§3.1 A) | neco |
| AQ2 | デスクトップ外殻の最終形: Tauri (Rust 外殻) を残す / C++ webview 外殻に替える / C++ ネイティブ UI | 当面 Tauri を残し、S8 の時点で判断。security の「C++ desktop-gui」表記との整合もここで決める | neco |
| AQ3 | Ars プラグインの置き場: Synergos repo に Rust で残す / Ars repo へ移す | Rust の IPC v2 client として Synergos に残す (Ars は Rust) | neco、Ars の所有者 |
| AQ4 | Linux / macOS の実行時検証のホスト (WSL2 で Linux の netns 試験を行うか、別の Linux 機・Mac 機を用意するか) | Linux は WSL2 で MN-05 を試し、macOS は実機を用意するまで「未検証」 | neco (設備) |
| AQ5 | ビルドの予算 (clean build の時間とピーク private bytes) | 25 分 / 8 GiB (暫定。S0 の計測後に確定) | neco |
| AQ6 | S2 のローカル専用 C++ daemon を利用者の実プロジェクトで使ってよいか | 試験プロジェクトだけ。実プロジェクトは S4 の flag day 以降 | neco |
| AQ7 | relay を `synergos-node` の mode にするか、relay 専用バイナリを作るか | mode (transfer の 1 バイナリ方針)。配備の小ささが要るなら同じライブラリで link 構成だけ分ける | neco |
| AQ8 | MPL-2.0 の依存 (WebRTC の候補 libdatachannel) を認めるか | 個別承認で認める (改変せず別 library のまま) | neco (security M29 と同じ判断者) |
| AQ9 | HTTP server 部品を自作するか既存ライブラリにするか | 通信文書の TLS / WebSocket の選定と揃える | 通信文書の担当 → neco |
| AQ10 | MessagePack codec を自作するか msgpack-c を使うか | 自作 (境界付き decode を契約どおりに書ける。fuzz で守る) | neco |
| AQ11 | 「2026-12-11 のレビュー」の記録を repo に置くか (本 repo に記録が無く、本書 §3.4 は利用者の要約に依拠している) | `spec/plan/problem_logs/` に要約を置く | neco |
| AQ12 | OpenSSL の取り込みを全モジュールで揃えるか (= 通信文書 TQ2)。1 プロセスに OpenSSL の版が 2 本入るのを防ぐ。**S3 着手前の必須決定** | 案 1: custody もピン留め OpenSSL (3.5 LTS、source ビルド、`SYNERGOS_DEPS_PREFIX`) に揃える。案 2: custody の digest を BLAKE3 と自前の SHA-256 に寄せて OpenSSL を外し、OpenSSL は通信層だけにする。既定は案 2 (依存が 1 本で済み、transfer M01 の単一パスと合う) | neco |

## 11. 参考資料

- 本 repo: `spec/plan/cpp-migration.md`、`spec/plan/full-migration-progress.md`、`spec/plan/native-custody-transaction.md`、`spec/plan/redesign-security.md` (§0、§3.18 D-22、§4.26 M29、§4.32 NR、§5)、`spec/plan/redesign-transfer-efficiency.md` (§0、§4.8 M08、§4.18 M26、§4.30〜§4.33、§5)、`spec/plan/redesign-ai-game-dev.md` (§0、§3.8 D-A18、§4.17 M25、§4.18 M26、§4.26、§5)、`spec/domains/*.domain.json`、`CMakeLists.txt`、`*/native/CMakeLists.txt`、`praesidium.json`、`fuzz/registry.json`、`.anatomia/layers.json`、`.cargo/config.toml`、`scripts/measure-build-memory.py`、`scripts/gate/`、`scripts/verify.cmd` (52fcfee)。
- 外部: Asio (think-async.com、BSL-1.0)、C++20 coroutine (ISO/IEC 14882:2020 [dcl.fct.def.coroutine])、構造化並行性の考え方 (P2300 std::execution)、multiformats (CID / multihash / multicodec の仕様、IPFS 文書が参照する)。
