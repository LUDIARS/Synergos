# Synergos C++ 再設計 — IPFS 内容形式とファイルストリーム

- 作成日: 2026-12-13
- 対象: Synergos `design/cpp-multi-transport-ipfs` @ de7300a
- 関連文書: 同時に起案する `spec/plan/redesign-cpp-transports.md` (複数通信手段の層) と `spec/plan/redesign-cpp-architecture.md` (C++ 全体構成と移行計画)。既存の正本 `spec/plan/redesign-transfer-efficiency.md` (以下「転送効率文書」。TRANSFER-Mxx、D-Txx、SPEC-SY-txf2 ほか)、`spec/plan/redesign-security.md` (以下「security 文書」。SPEC-SY-pull-only-receive、SPEC-SY-path-policy、SPEC-SY-decode-bounds ほか)、`spec/feature/content-http.md`、`spec/feature/native-contracts.md`、`spec/plan/cpp-migration.md`、`docs/versioning-design.md`。
- 判断の前提: 2026-12-13 の利用者決定 3 点。(1) Synergos を Rust から C++20 へ作り直す (ネイティブ実装は各モジュールの `native/` 配下)。(2) 通信手段は QUIC に加えて TCP+TLS 1.3、WebSocket / WebTransport、WebRTC DataChannel、LAN 直結・ローカル転送を持つ (別文書)。(3) 内容は IPFS の形式を採る: CIDv1、multihash (BLAKE3 = 0x1e)、UnixFS / DAG、CAR ストリーム、Bitswap 相当のブロック交換。ただし公開 IPFS 網・公開 DHT にはつながず (private)、会員認証は独自 (Cernere)。kubo 等の標準ツールで CAR を読めることが望ましい。
- 本書の ID: 判断 D-I01〜、機構 IPFS-M01〜、契約 SPEC-SY-ipfs-*、ゴール IG-01〜、未決事項 IQ1〜。4 軸の採点は転送効率文書 §3 冒頭の定義 (5 が最良、現状維持の AI 学習量は 5) に従う。
- 仕様値の確度: multicodec の値 (raw 0x55、dag-pb 0x70、dag-cbor 0x71、sha2-256 0x12、blake3 0x1e、car 0x0202)、CIDv1 の二進形 (`varint(1) ‖ varint(codec) ‖ multihash`)、multihash の形 (`varint(code) ‖ varint(len) ‖ digest`)、CARv1 の構造 (varint 長付きの DAG-CBOR header `{version: 1, roots}` と、`varint(len) ‖ CID ‖ block` の section 列) は確かな値として書く。CARv2 の header 配置・UnixFS / dag-pb の protobuf field 番号・kubo の既定値と制限は記憶に基づくので **(要確認)** を付け、§6 の golden vector で確定させる。

## 0. 結論 (先に)

- **同一性は変えない。表現を IPFS に揃える。** 正準の内容同一性は転送効率文書 D-T01 の「実体全体の BLAKE3-256 (= Bao root)」のままとし、その CID 形を `CIDv1(raw 0x55, blake3 0x1e, 32 B)` と定める。この 36 バイトの二進形 (以下 **CID36**) を wire・store・ログ・CAR の共通表記にする。Bao root と CID の digest は同じ 32 バイトで、別フィールドは持たない (D-I01)。
- **UnixFS DAG は実体から決定的に導く「派生ビュー」にする。** プロファイル `sy-unixfs-v1` (256 KiB の raw leaf、balanced layout、1 node 最大 174 link、CIDv1、BLAKE3) で、256 KiB 以下のファイルは UnixFS root がそのまま同一性 CID に一致する。それより大きいファイルの UnixFS root は同一性とは別の値で、保存せず必要時に計算する。Bao の節点値は位置 (chunk counter) に依存し ROOT フラグを持たない chaining value で、leaf を単独でハッシュした値とは一致しないため、DAG と Bao は統合できない (D-I02)。
- **プロジェクトの版は署名 manifest format 2 が正本のまま。** UnixFS ディレクトリは export 時の派生物で、受信のパスはいつも署名 manifest から取る (D-I03、SPEC-SY-path-policy)。
- **ブロック交換は TXF2 の上で行い、Bitswap の wire (BSW1) は復活させない。** want-have / want-block / have / dont-have / cancel を TXF2 の `PROBE` / `WANT`・`WANT_MANY` / `HAVE` / `DONT_HAVE` / `CANCEL` に対応させる。受信側主導・未要求 push なしの TXF2 の性質をそのまま引き継ぐ (D-I04)。非会員は本文の前に `RESET 0x5303` で拒否し、会員にはプロジェクト外の CID を `DONT_HAVE` で答える。TXF2 へは `blake3[32]` → `cid[36]` の置換と `PROBE`・`DONT_HAVE`・逐次読みフラグの追加を [変更提案] として出す (§4.9)。
- **CAR は保存・可搬・相互運用の形式。** CARv1 (root 1 個、DFS 前順、重複なし) を export / import とオフライン seeding に使い、受信は「親で予告された CID と一致したブロックだけを書く」逐次検証にする。ただし大きいファイルでは CAR 由来の範囲を「全体照合待ち」として別に持ち、実体全体の BLAKE3 が同一性 CID と一致した時点で一括して検証済みにする。それまでは配信も `ReadRange` もしない。CARv2 は索引付きのローカル保管にだけ使う。P2P の転送経路は CAR ではなく TXF2 (D-I05)。
- **ファイルストリーム**: TXF2 の逐次モードで、Bao 検証済みの先頭範囲を IPC の `ReadRange` と VFS に即時に出す。未検証のバイトは誰にも返さない (IPFS-M06)。
- **2026-12-11 レビューの 3 指摘は構造で消す**: Bitswap クライアントの受信量無制限・タイムアウトなし (→ BSW1 を移植しない。全受信は予約済みの `WANT` への応答で、署名源の size が上限、idle と総時間の両期限つき)、CID 形式を検証せずストア外のパスになる (→ 文字列 CID をパスに使わない。単一の CID36 検証関数を通った 32 バイト digest の hex だけがパスになる)、未 publish の編集を上書きする (→ 作業ツリーへの反映は索引の検証済み状態と一致する時だけ。不一致は衝突として退避し上書きしない)。
- **依存**: BLAKE3 公式 C 実装だけを FetchContent + URL_HASH で取り込む。CID・multihash・multibase・varint・dag-pb・DAG-CBOR の部分集合・CAR・Bao は自前実装 (合計の見積り 2,500〜3,500 行)。libprotobuf と C++ の IPFS ライブラリは入れない。kubo は試験ベクトルの生成にだけ使い、オフライン・ネットワーク無効で動かし、リンクしない (D-I06)。

## 1. 背景・ゴール・非ゴール

### 1.1 背景

- 現行 Rust の `synergos-net/src/content/` は「IPFS / Bitswap の最小版」と自称するが、CID は文字列 `blake3-<hex64>` で multiformats と互換でない (`synergos-net/src/content/mod.rs:12-13`、`block.rs:7-10`)。DAG は MessagePack の `ChunkDag{total_size, chunks}` で、固定 256 KiB 分割の平坦な 1 段 (`chunker.rs:21-27, 36-41`)。Bitswap は magic `BSW1` の独自 frame で、`Want(cid)` → `Block | NotFound` を QUIC の bidi stream で運ぶ (`bitswap.rs`)。
- 転送効率文書は、この平坦 DAG と固定 chunker を superseded とし移植しない (TRANSFER-M27、§4.19)。security 文書は BSW1 (bitswap)・DHT・FileWant を C++ へ移さない (security §4.4 の「除去する stream 種別」、X4、D-23)。
- `synergos-core/src/content_http/` (SPEC-SY-content-http) は既存の block CID と ChunkDag をそのまま使う capability 付き HTTP 転送で、独立に信頼した root から閉包を検証し、各ブロックの BLAKE3 を検証してから永続化し、既存の出力先を壊さない。仕様自身が「standard IPFS interoperability, CDC, Bao or native TXF2」ではないと明記している (`content-http.md:56-57`)。
- 2026-12-13 の利用者決定で内容形式を IPFS に揃えることになった。転送効率文書の決定 (BLAKE3 + Bao、TXF2、manifest format 2、chunk store、range plan、custody v2) とぶつからない形で IPFS の形式を入れる必要がある。

### 1.2 現状の欠陥 (置き換え対象のコードで確認したもの)

| # | 欠陥 | 根拠 | 本書の対処 |
|---|---|---|---|
| CF-01 | CID が非標準文字列。kubo・go-car・js-multiformats と相互運用できない | `block.rs:7-10` | IPFS-M01 (CID36) |
| CF-02 | 文字列 CID をそのままパスにする。`..` や区切り文字を含む CID で store 外を読み書きできる (2026-12-11 指摘 2) | `store.rs:77-85` (`path_for` が `cid.0` を 2 文字で割って `join`) | IPFS-M01、IPFS-M05 (検証済み digest の hex だけをパスにする) |
| CF-03 | Bitswap の受信が 1 frame 16 MiB × wantlist 1024 で、frame 長を見て一括確保、wantlist は全 decode 後に検査、クライアントにタイムアウトなし (2026-12-11 指摘 1、SEC-DA-02、SEC-DA-03) | `bitswap.rs:37-39, 117-122, 237, 260`、`session.rs` (期限の引数なし) | IPFS-M04 (BSW1 を移植せず TXF2 の予約と期限に載せる) |
| CF-04 | Bitswap サーバが任意 CID を任意の peer に返す。プロジェクト範囲・peer 識別なし (SEC-AZ-06) | `bitswap.rs:228`、`daemon.rs:820-821` | IPFS-M04 (要求は `project_ref` と会員資格に束ねる) |
| CF-05 | 受信が作業ツリーの未 publish 編集を上書きしうる (2026-12-11 指摘 3) | `synergos-core/src/exchange/mod.rs:764-769, 795` (security SEC-IN-01 と同じ経路) | IPFS-M07 (SPEC-SY-ipfs-materialize) |
| CF-06 | DAG が平坦 1 段で、100 GB では root が 381,470 件の CID 列 (約 27 MB の MessagePack) になる | `chunker.rs:21-27` | IPFS-M02 (balanced、174 分岐) |
| CF-07 | 範囲検証がブロック単位 (256 KiB) だけで、範囲 pull・再開と結びつかない | `chunker.rs`、`session.rs` | Bao (D-T01) を wire の検証に使い、DAG は派生ビュー (D-I02) |

2026-12-11 のレビュー指摘 3 件は依頼文で示されたもので、本 repo の文書にはまだ記録が見当たらない。上表の根拠は本書の作成時に該当コードを読んで確かめた位置である。

### 1.3 ゴール (測定可能な到達条件)

「(推定)」は計算や調査からの見積りで、§6 の計測で置き換える。計測プロファイルは転送効率文書 §1.2 と同じ (`lan`、`wan30`、`wan100`、`wan100-loss`)。

| # | ゴール | 目標値 |
|---|---|---|
| IG-01 | 同一性の一致 | `spec/vectors/content-identity/` の全 vector で、CID36 の digest = BLAKE3-256 = Bao root。CID 文字列 (base32) の往復一致 100 %。Synergos と Curare の Revisor ケースで差 0 |
| IG-02 | kubo との相互運用 | (a) Synergos が export した CAR を、固定版の kubo がオフラインで `dag import` し、`cat` の結果が元バイトと 100 % 一致。(b) kubo が `--cid-version=1 --raw-leaves --chunker=size-262144 --hash=blake3` (要確認) で作ったファイルの root CID が Synergos の `sy-unixfs-v1` と一致。(c) kubo が export した CAR を Synergos が import し、検証付きで復元できる |
| IG-03 | 派生ビューの費用 | UnixFS の非 leaf 節点の総量 ≤ 実体の **0.03 %**、CAR の枠の費用 ≤ **0.05 %**。publish の読込は転送効率文書 TG-04 のまま (UnixFS は publish 時に計算しないので追加読込 0) |
| IG-04 | 小ファイル大量 | `wan100` で 16 KiB × 100,000 ファイル (1.6 GB) の取得 ≤ **40 秒** (推定。16 KiB では件数 4,096 と合計 64 MiB の上限が同時に効き、1 本 4,096 件で ⌈100,000 / 4,096⌉ = 25 本。受信側の永続化の一括化が前提) |
| IG-05 | ファイルストリーム | 100 GB の実体で、`WANT` 送出から最初の検証済みバイトが `ReadRange` に出るまで ≤ **1 RTT + 2 frame 時間**。逐次読みの throughput ≥ 転送効率文書 TG-01 の **90 %** |
| IG-06 | 不正入力への耐性 | 未要求の本文は永続化 0 バイト。CID 由来のパスが store の外に出る件数 0 (property test 10^6 件)。壊れた CAR (10^6 件の偽ブロック、巨大な宣言長) の import で RSS ≤ **64 MiB**、確保前に拒否。fuzz の crash 0 (SPEC-SY-decode-bounds の夜間 fuzz) |
| IG-07 | CAR import の規模 | 100 GB 実体の CAR を import して RSS ≤ **256 MiB** (転送効率文書 TG-14 と同じ上限)。中断後の再 import は全体照合待ちの先頭範囲をハッシュし直さない (section を長さで読み飛ばす)。全体の BLAKE3 が一致するまで、CAR 由来の範囲は `ReadRange`・VFS・配信に 1 バイトも出ない |

### 1.4 非ゴール

| 範囲 | 扱い |
|---|---|
| 公開 IPFS 網への参加、公開 DHT (Amino / kad-dht)、公開 gateway、IPNI | しない。libp2p も使わない。kubo は試験の vector 生成でだけ、オフライン・`Routing.Type=none`・空 bootstrap で動かす |
| IPNS、DNSLink、名前の可変参照 | しない。可変の参照は署名 Head (SPEC-SY-replication-stream) が持つ |
| Bitswap / Graphsync の wire 互換 | しない。意味だけを TXF2 で表す (D-I04)。security の BSW1 除去を維持する |
| kubo `ipfs add` の既定 (CIDv0、sha2-256、dag-pb leaf) と同じ CID を出すこと | しない。必要なら export 時の変換 (sha2-256 プロファイル、IPFS-M03) で出す |
| ディレクトリの UnixFS CID を kubo と一致させること | しない。kubo が「読める」ことだけを保証する (HAMT の閾値は実装依存のため) |
| 会員・権限・失効 | Cernere と security 文書が正本。本書は参照だけ |
| 通信手段 (QUIC 以外の transport) | `redesign-cpp-transports.md` が正本。本書は TXF2 を載せる stream に求める性質だけを書く (§4.11) |
| CDC とチャンク保管 | 転送効率文書 TRANSFER-M27 / M28 のまま。チャンクを CID として wire や一覧に出さない (§3.3) |

## 2. 既存決定との関係

| 既存 | 本書での扱い |
|---|---|
| D-T01 / SPEC-SY-content-identity (BLAKE3-256 + 16 KiB グループの Bao outboard) | 維持。CID 表記を足すだけ ([変更提案 P2] は追記) |
| D-T02 / D-T03 / SPEC-SY-chunk-store (CDC は常時稼働の役割だけ) | 維持。UnixFS は固定長 leaf で、CDC 境界を DAG に出さない |
| TRANSFER-M02 (不変の object store、単一書込の受信) | 維持し、配置規則とパス導出を本書の SPEC-SY-ipfs-blockstore で具体化する |
| SPEC-SY-manifest-v2 | 維持。版の正本は manifest。UnixFS ディレクトリは派生 (D-I03)。entry chunk を DAG-CBOR にする案は IQ2 |
| SPEC-SY-txf2 | 意味は維持。CID36 化と frame 追加を [変更提案 P1] |
| SPEC-SY-replication-stream (署名 Head、HaveSet) | 維持。HaveSet の要素は同一性 CID の digest (= blake3) のまま |
| SPEC-SY-object-get (HTTP の範囲取得) | 維持。CAR 形の応答は IQ6 の追加案 |
| SPEC-SY-pull-only-receive / path-policy / decode-bounds / displaced-preimage | 本書の全機構がこれに従う。CAR import も「未要求の受信」とみなさない条件を §4.3 で定める |
| SPEC-SY-content-http (Rust の HTTP block 転送) | C++ へ移植しない [変更提案 P4]。検証の不変条件 (独立した root、永続化前の検証、上書きしない公開) は本書の契約へ吸収する |
| `docs/versioning-design.md` §3.3 (objects は全体ハッシュの内容アドレス、ハードリンク禁止) | 維持 |

## 3. 設計判断と選択肢の比較

### 3.1 D-I01 同一性と CID の関係

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. 現行の文字列 `blake3-<hex>` を続ける | 5 | 5 | 1 (標準ツールで読めない、CF-01・CF-02 が残る) | 1 |
| B. kubo 既定 (dag-pb、sha2-256、CIDv0) の UnixFS root を正準にする | 3 | 2 | 2 (D-T01 を捨て、Bao の範囲検証を失い、同一性が分割パラメータに依存) | 2 |
| C. UnixFS (dag-pb、BLAKE3) の root を正準にする | 3 | 2 | 3 (同じバイトでも分割パラメータで CID が変わる。Bao root と一致しない) | 3 |
| **D. 正準は実体全体の BLAKE3 (D-T01 のまま)。CID 形は `CIDv1(raw, blake3-256)` = CID36。UnixFS root は派生値** | 4 | 4 | 5 | 5 |

**採用: D。** 同一性の 32 バイトは manifest・Head・HaveSet・custody 受付・受領証で既に使う値で、CID はその前に固定 4 バイト `0x01 0x55 0x1e 0x20` を付けた表記にすぎない。ファイル全体の CID と Bao root は「同じ digest を持つ」ので別に持たない。UnixFS root はファイルが 256 KiB を超える時だけ別の値になり、保存せずに計算する (IPFS-M02)。kubo 既定の sha2-256 との互換は export 時の変換で得る (IPFS-M03)。B・C は D-T01 の変更になり、Curare との共通同一性 (Q2) をやり直すことになる。

**BLAKE3 と sha2-256 の比較 (kubo との互換の釣り合い)。** BLAKE3 は木構造なので、Bao による 16 KiB 単位の範囲検証、多スレッドのハッシュ (128 MiB 以上)、転送効率文書の単一パス計算をそのまま使える。kubo は既定で sha2-256 を使うが、multihash として blake3 (0x1e) を登録済みで、`--hash=blake3` での add と blake3 CID を含む CAR の import ができる (要確認。IG-02 の vector で確定し、不可なら IQ4 で sha2-256 export を既定にする)。

### 3.2 D-I02 Bao と UnixFS DAG の関係

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. Bao だけ (DAG を持たない) | 4 | 5 | 2 (CAR・kubo 互換が得られない) | 2 |
| B. UnixFS DAG だけ (Bao をやめ、256 KiB leaf を検証単位にする) | 3 | 3 | 2 (検証単位が 16 倍粗い、同一性と root が別、SPEC-SY-envelope-encryption の 16 KiB 境界と合わない、D-T01 の変更) | 2 |
| C. leaf を Bao のグループに合わせ、Bao の節点値を DAG の link にする | 2 | 2 | 1 (成立しない: Bao の非 root 節点の値は BLAKE3 の chaining value (CV) である。chunk の CV は実体内の位置 (chunk counter) に依存し、ROOT フラグを持たない。leaf を単独でハッシュした値 (counter 0、ROOT フラグ付き) とは一致しないので、multihash 0x1e の値として使えない) | 1 |
| **D. wire の範囲検証は Bao、UnixFS DAG は実体から決定的に導く派生ビュー。256 KiB 以下のファイルでは両者の CID が一致** | 4 | 4 | 5 | 5 |

**採用: D。** 費用の比較 (100 GB の実体、§3.5): Bao outboard は約 391 MB (0.39 %)、UnixFS の非 leaf 節点は約 20 MB (0.02 %)。B は保管が小さいが、範囲検証の粒度・暗号 segment との整合・同一性の安定を失う。D の UnixFS 節点は保存しないので保管費用は 0 で、export のたびに leaf を 1 回ずつハッシュする CPU を払う (8 コアで約 10 秒 / 100 GB、推定)。

### 3.3 D-I03 ディレクトリとプロジェクト版の表現

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. 版を UnixFS ディレクトリ DAG で表し、manifest を廃止 | 2 | 1 | 3 (パスが DAG のブロックから来る。署名・tombstone・high-water・Curare の collection 登録をすべて作り直し) | 2 |
| B. manifest format 2 を正本、UnixFS ディレクトリを export 時の派生物 | 4 | 4 | 4 | 5 |
| C. B に加えて、manifest の entry chunk (約 64 KiB) を DAG-CBOR (0x71) で符号化し、`manifest_root` を CID にする | 3 | 3 | 5 (manifest 自体が IPLD として歩け、CAR に同梱でき、TXF2 の WANT で取れる) | 5 |

**採用: B を既定、C は IQ2 で判断。** C は SPEC-SY-manifest-v2 と、同じ entry-chunk 符号化を使う Curare の SPEC-CU-collection-version の変更になるため、本書単独では決めない。どちらの場合も、受信と展開のパスは署名 manifest から取り、UnixFS の link 名は使わない (SPEC-SY-path-policy)。UnixFS ディレクトリは CAR export でだけ生成する。

**チャンク (CDC) を CID にしない理由。** SPEC-SY-chunk-access は、wire と一覧に出るチャンク id を `HMAC(project_dedup_key, chunk_blake3)` にすることを求める。チャンクを `CIDv1(raw, blake3)` として出すと、平文の内容ハッシュがプロジェクトの外でも比較できる値になる。よってチャンク保管の内部表現は CID 化せず、UnixFS の leaf は固定 256 KiB とする。

### 3.4 D-I04 ブロック交換の正をどこに置くか

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. Bitswap 1.2 の wire (libp2p) をそのまま実装 | 2 | 1 (libp2p・protobuf・peer routing の取込。BSW1 除去と矛盾) | 3 | 2 |
| B. BSW1 (現行の独自 frame) を C++ へ移し、境界を足す | 4 | 3 | 2 (push 型の応答と wantlist の意味論が TXF2 と二重になる) | 2 |
| **C. Bitswap の意味 (want-have / want-block / have / dont-have / cancel) を TXF2 の frame に対応させ、TXF2 だけを正にする** | 4 | 4 | 5 | 5 |
| D. CAR のストリームを P2P 転送の正にする (要求 = root + 範囲、応答 = CAR) | 3 | 3 | 3 (再開・複数送信元の stripe・16 KiB 検証が CAR の外に要る) | 3 |

**採用: C。** TXF2 は既に受信側主導・範囲・再開・複数送信元・RECEIPT を持ち、SPEC-SY-pull-only-receive を構造で満たす。Bitswap との差は (1) 「持っていない」の即答 (dont-have) と (2) 複数 CID の存在確認 (want-have) だけで、frame を 2 つ足せば埋まる (§4.9 [変更提案 P1])。D は CAR の export / import とオフライン seeding に使う (D-I05)。

### 3.5 性能の見積り

**100 GB 級の 1 ファイル** (100 × 10^9 バイト):

| 項目 | 計算 | 値 |
|---|---|---|
| Bao の 16 KiB グループ数 | 10^11 / 16,384 | 6,103,516 |
| Bao outboard | (グループ数 − 1) × 64 B | 約 391 MB (0.39 %) |
| TXF2 の DATA frame (1 MiB) | 10^11 / 2^20 | 95,368 frame。各 frame の Bao slice は約 5.5 KB (frame 内 63 節点 + root までの約 23 節点、× 64 B)、約 0.5 % |
| UnixFS leaf (256 KiB) | ⌈10^11 / 262,144⌉ | 381,470 |
| UnixFS 非 leaf 節点 (174 分岐) | 2,193 + 13 + 1 | 2,207 節点、各約 9 KB (link 約 47 B × 174 + blocksizes)、合計約 20 MB (0.02 %) |
| CAR の枠 | leaf ごとに varint 3 B + CID 36 B、+ 非 leaf 節点 | 約 15 MB + 20 MB = 約 35 MB (0.035 %) |
| UnixFS の計算 (export 時) | leaf ごとの BLAKE3。独立なので並列 | CPU は 8 コアで約 10 秒 (推定)。実際の上限は読込 (NVMe 3 GB/s で約 33 秒) |
| 現行 Rust の平坦 DAG | root 1 個に 381,470 CID | root block 約 27 MB (16 MiB 上限を超え、現行実装では 100 GB を運べない) |

結論: 大きな実体は TXF2 + Bao で運び、UnixFS は export の時だけ作る。publish の読込は転送効率文書の 1 回のまま増えない。

**小ファイル大量** (AI データセット・ゲーム資産。例: 200,000 ファイル、平均 50 KiB、合計約 10 GB):

| 項目 | 値 |
|---|---|
| UnixFS 節点 | 256 KiB 以下はすべて単一 raw block で、root = 同一性 CID。DAG の追加費用 0 |
| 要求 | `WANT_MANY` は ≤ 4,096 件かつ合計 ≤ 64 MiB (SPEC-SY-ipfs-block-exchange)。平均 50 KiB では合計の上限が先に効き、1 本 ⌊64 MiB / 50 KiB⌋ = 1,310 件、⌈200,000 / 1,310⌉ = 153 本。1 本の要求は 1,310 × (36 + 8) B ≈ 56 KiB。peer あたり同時 2 本なので往復の待ちは回線に隠れる |
| wire の費用 | item ごとの DATA header 約 24 B + `bao_slice` (SPEC-SY-txf2 では DATA は常に `bao_slice_len` を持つ)。実体全体を 1 frame で送る場合の slice は親節点 (グループ数 − 1) × 64 B で、16 KiB 以下は 0 B、50 KiB (4 グループ) は 192 B。受信側は Bao で照合してから永続化キューへ渡す |
| 回線時間 (`wan100`、1 Gbps) | 約 80 秒 |
| 永続化 (ファイルごとに fsync) | NTFS で 1,000〜3,000 ファイル/秒 (推定) → 67〜200 秒。**回線より遅い** |
| 永続化 (一括の耐久化、IPFS-M05) | 5,000〜10,000 ファイル/秒 (推定) → 20〜40 秒。回線律速に戻る |

結論: 小ファイルの律速はディスクのファイル作成で、wire ではない。IPFS-M05 で永続化をバッチ単位にする。極小ファイル (≤4 KiB) を個別ファイルにせず `blocks.db` に置く案は IQ5。

### 3.6 D-I05 CAR の採否

| 案 | AI 学習量 | 作業コスト | 解決度 | 主目的との一致度 |
|---|---|---|---|---|
| A. CAR を使わない (独自の束ね形式) | 4 | 4 | 2 (標準ツールで読めない) | 2 |
| **B. CARv1 を export / import とオフライン seeding に採用 (root 1 個、DFS 前順、重複なし)。CARv2 は索引付きのローカル保管 (読み専用の archive) にだけ使う** | 4 | 4 | 5 | 5 |
| C. CARv2 を全用途の正にする | 3 | 3 | 4 (末尾の索引は逐次生成のストリームと相性が悪い) | 3 |

**採用: B。** CARv1 は先頭に root があり、DFS 前順なら各ブロックは親の link で予告された後に届くので、受信側は「次に来るべき CID」の stack と照合しながら書ける (逐次検証)。この順序は IPFS の trustless gateway の `order=dfs` 相当である (要確認)。ただし大きいファイルの UnixFS root は CAR の自己申告で、CAR には Bao outboard も無い。そのため CAR から書いた範囲は、実体全体の BLAKE3 が同一性 CID と一致するまで「全体照合待ち」であり、TXF2 の検証済み bitmap には入れない (IPFS-M03)。再開は「全体照合待ちの先頭範囲」と直列化した BLAKE3 の状態を持ち、同じ CAR を読み直す時はその範囲の section を長さで読み飛ばす。範囲指定の CAR (`entity-bytes` 相当、root から対象 leaf までの節点 + 対象 leaf) は IQ6 で HTTP 面に足すか決める。

### 3.7 D-I06 依存ライブラリ

| 部品 | 候補 | 評価 | 推奨 |
|---|---|---|---|
| BLAKE3 | 公式 C 実装 (BLAKE3-team/BLAKE3 の `c/`) | SIMD 実装 (SSE2/4.1、AVX2、AVX-512、NEON) を持ち、CMake を同梱 (要確認)。ライセンスは CC0-1.0 または Apache-2.0 (版によって Apache-2.0 WITH LLVM-exception を含む。要確認) | **採用**。FetchContent + URL_HASH で固定 |
| Bao (16 KiB グループの outboard) | C / C++ の成熟した実装は見当たらない (Rust の `bao`、`bao-tree` が参照実装) | 公式 C 実装の公開 API は非 root の chaining value を出さないので、内部関数 (`blake3_impl.h` の compress 系) を使う薄い層が要る | **自前実装** (約 600〜900 行)。期待値は Rust `bao-tree` で一度だけ生成して commit (IQ8) |
| multiformats (varint、multibase base32 / base58btc、multihash、CID) | cpp-libp2p (Apache-2.0、Boost と outcome に依存)、各言語の参照実装 | cpp-libp2p は依存が重く、libp2p 自体を使わないので過大 | **自前実装** (約 400 行)。js-multiformats / go-cid の vector で検査 |
| dag-pb | libprotobuf (BSD-3)、nanopb (zlib) | dag-pb は field 順の強制 (Links を Data より前)・未知 field の拒否など、汎用 protobuf より厳しい規則を持つ (要確認)。汎用ライブラリでは別に検査が要る | **手書き** (PBNode / PBLink / UnixFS Data の 3 メッセージ、約 400 行)。libprotobuf は入れない (peer wire が MessagePack である転送効率文書 SPEC-SY-peer-wire とも一致) |
| DAG-CBOR | tinycbor (MIT)、libcbor (MIT) | DAG-CBOR は長さ確定・キー整列・tag 42 だけ等の決定性規則を持ち、汎用 CBOR では別に検査が要る | **手書きの部分集合** (CAR header、IQ2 採用時の manifest chunk。約 400 行) |
| CAR v1 / v2 | go-car、js-car (参照) | 構造が単純 | **自前実装** (約 500 行) |
| murmur3-x64-64 (UnixFS HAMT のハッシュ) | 公開ドメインの参照実装 (SMHasher の MurmurHash3) | HAMT ディレクトリの export にだけ要る。x64_128 の上位 64 bit を使う規則 (要確認) | **自前実装** (約 100 行)。kubo 生成の HAMT ディレクトリの vector で検査 |
| SHA-256 (export の sha2-256 プロファイル) | 既存の `synergos-custody/native/digest_openssl.cpp` / `digest_windows.cpp` | 既に使っている | **再利用** |
| kubo | go-ipfs / kubo (MIT / Apache-2.0) | 試験ベクトルの生成と相互運用試験だけ | **リンクしない**。版とバイナリのハッシュを vector の README に記録し、生成物を commit。Revisor ケースは kubo もネットワークも要らない |

取込の規則 (オフライン再現、ライセンス許可表、承認行) は全体構成文書の SPEC-SY-arch-dependency-intake に従い、本書は選定だけを持つ。自前実装の合計は約 2,600〜3,600 行の見積り。BLAKE3 の FetchContent はルートの `CMakeLists.txt` の 1 か所に置き (overview §2 B6)、L1 の各 target (`synergos_cid` ほか) と custody の digest 層はそれを link する。下位の CMakeLists で再宣言しない。ピン留めは既存の書き方 (`CMakeLists.txt` の yyjson、`synergos-net/native/trust/CMakeLists.txt` の Monocypher) に揃え、`URL https://github.com/BLAKE3-team/BLAKE3/archive/refs/tags/<tag>.tar.gz` と `URL_HASH SHA256=<64 hex>` で固定する。タグは実装時点の最新安定版を選び、上流履歴の審査 (外部 import ゲート) を通す。

## 4. 再設計の内容

各節の順序は転送効率文書 §4.0 に従う (区分 → 目的 → 契約 → 仕組み → 不変条件 → 失敗時 → 変更対象 → 担保手段)。契約の種別 W / A / X も同じ凡例 (W = wire・保存形式、A = 追加的、X = 外部依存)。

### 4.1 IPFS-M01 CID36 と単一の CID 検証関数

- 区分: 互換契約の変更 (SPEC-SY-ipfs-cid、W)。対象: CF-01、CF-02。フェーズ: S0 仕様と vector、S1 codec。
- 目的: CID の二進形・文字列形・許す codec と hash を閉じた集合にし、検証関数を 1 つにする。文字列 CID がパスや鍵に直接使われる経路を無くす。
- 契約 SPEC-SY-ipfs-cid (正本: 本書):

  > Synergos content addresses are CIDv1 with a BLAKE3-256 multihash. The binary form used on the wire, in stores and in CAR files is the fixed 36-byte **CID36** = `0x01 ‖ codec ‖ 0x1e ‖ 0x20 ‖ digest[32]`, where `codec ∈ {0x55 raw, 0x70 dag-pb, 0x71 dag-cbor}` (each a one-byte varint). The **identity CID** of an object is `CID36(raw, BLAKE3-256(whole object))`; its digest is the SPEC-SY-content-identity value and the Bao root, so no separate field exists. The text form is multibase base32 lower-case (`b` prefix); Identity (0x00) multihashes and inline CIDs are rejected. Every CID from a peer, a file, IPC or a CLI argument passes one validator, `parse_cid`, that returns a `ContentId` (a CID36) or an error; only a `ContentId` may reach the wire, the object store, `blocks.db`, `state.db`, IPC or a path. The CAR importer alone uses a second parser, `parse_foreign_cid`, which accepts CIDv0, base58btc and CIDv1 with a sha2-256 multihash and returns a `ForeignCid`; a `ForeignCid` can only be compared with a hash computed locally over received bytes, cannot be converted into a `ContentId`, a path or a key, and is never stored or sent. CIDv0, base58btc and sha2-256 CIDs are never emitted, except by the sha2-256 export profile of SPEC-SY-ipfs-car. No code derives a filesystem path, a SQL key or a log field from an unvalidated CID string. The expected CID of any content comes from a signed Head or manifest entry, never from the holder.

- 仕組み: C++ の `ContentId` 型 (36 バイト固定、`codec()`・`digest()`) と `parse_cid(bytes|text) → expected<ContentId, error>` を 1 か所に置く。CAR 読込専用の `ForeignCid` 型 (可変長、`hash_code()`・`digest()` だけを持ち、`ContentId` への変換関数を持たない) と `parse_foreign_cid(bytes|text) → expected<ForeignCid, error>` は CAR importer の内部にだけ公開する (別 header、他 target から include できない)。`ForeignCid` は「受信したブロックをローカルで sha2-256 か BLAKE3 でハッシュした値と一致するか」の照合にだけ使い、照合後は実体全体の BLAKE3 から `ContentId` を作り直す。文字列化は base32 だけ。raw + BLAKE3 の CID 文字列は `bafkr4i` で始まる (要確認、vector で確定)。manifest format 2 の `blake3` (hex) は変えず、CID は表示と CAR の時に導く。
- 不変条件: CID36 以外の CID (sha2-256、identity、CIDv0) は peer wire と object store に入らない (型が `ForeignCid` なので渡せない)。検証前の CID はパス・鍵・ログに使わない (ログは検証失敗の種別だけを出す)。
- 失敗時: 検証失敗は `content.cid_invalid{source, reason}`。peer 由来なら stream を `decode.malformed` で切る (SPEC-SY-decode-bounds)。
- 変更対象: 新 `synergos-core/native/content/codec/cid.{hpp,cpp}` (L1 `synergos_cid`。以下の `content/` 配下のファイルも §4.11 の割り付けに従う)。置き換え対象: `synergos-net/src/content/block.rs`、`synergos-net/src/types.rs` の `Cid(String)`。
- 担保手段: ローカル検証ゲート (go-cid / js-multiformats 由来の vector、不正 CID の property test 10^6 件、`path_for` 相当にパス区切り・`..`・NUL を含む入力を与えて store 外に出ないこと) + ランタイム強制 (型で未検証 CID を渡せない)。

### 4.2 IPFS-M02 UnixFS 派生ビュー `sy-unixfs-v1`

- 区分: 互換契約の変更 (SPEC-SY-ipfs-unixfs-profile、A)。対象: CF-06、IG-02、IG-03。フェーズ S1 (codec)、S2 (export の CLI)。
- 目的: 実体と manifest から、kubo が読める UnixFS DAG を決定的に作る。同じバイトからはいつも同じ root CID が出ること。
- 契約 SPEC-SY-ipfs-unixfs-profile (正本: 本書):

  > Profile `sy-unixfs-v1` derives a UnixFS DAG from an object deterministically: fixed-size raw leaves (codec 0x55) of 262 144 bytes (the last leaf may be shorter), a balanced layout with at most 174 links per dag-pb node, CIDv1 with BLAKE3-256 for every block, no inline CIDs, no mode or mtime fields. An object of at most one leaf has no dag-pb node: its UnixFS root is its identity CID. A larger object's UnixFS root is a dag-pb node and is a derived value: it is not stored in the manifest, not used for equality, and recomputed from the verified object when needed. Directory nodes are produced only for CAR export from a manifest: names are the path segments of the signed manifest after SPEC-SY-path-policy normalization, links are sorted by name bytes, and a directory is written as a HAMT shard (fanout 256, hash murmur3-x64-64) when the estimated size of its unsharded node, the sum over its links of the name length in bytes plus the CID length in bytes, exceeds 262 144 bytes. Readers never take a destination path from a UnixFS link name when materializing project content. Block size limits: dag-pb nodes ≤ 1 MiB, leaves ≤ 262 144 bytes. Golden vectors include roots produced by a pinned kubo from the same bytes.

- 仕組み:
  - leaf の境界は 256 KiB の固定で、Bao の 16 KiB グループの 16 倍に揃う。leaf i は実体の `[i × 256 KiB, (i+1) × 256 KiB)` で、object store の範囲として読む (leaf を別ファイルにしない。IPFS-M05 の仮想 leaf)。
  - dag-pb 節点の UnixFS `Data` は `Type=File`、`filesize`、`blocksizes[]` (要確認: field 番号 Type=1、Data=2、filesize=3、blocksizes=4、hashType=5、fanout=6。PBNode は Data=1、Links=2 で、直列化では Links が先。PBLink は Hash=1、Name=2、Tsize=3)。
  - balanced layout と 174 分岐は kubo の既定に合わせる (要確認)。IG-02 (b) の vector で root の一致を確かめ、合わなければ kubo の生成器の規則に合わせて本契約の文言を直す。
  - ディレクトリの HAMT 閾値: 規範文の「link ごとの名前のバイト長 + CID のバイト長の合計が 262,144 バイトを超えたら HAMT」は kubo の既定 (`Import.UnixFSHAMTDirectorySizeThreshold` = 256 KiB の推定方式) に合わせた値である (要確認)。確定の手順: (1) S0 で固定版 kubo に、合計が 262,144 バイトの前後 (−1 link、ちょうど、+1 link) になる 3 つのディレクトリを add させ、sharding されたかを `dag get` で見る。(2) kubo の判定が「超えたら」か「以上なら」か、推定に Tsize 等を含むかを vector から読み、規範文の数値と比較演算子を合わせる。(3) 結果を `spec/vectors/ipfs/unixfs/hamt/` に置く。HAMT の CID は kubo と一致を求めず (非ゴール)、「kubo が読める」ことと閾値の判定一致だけを試験する。
  - publish では計算しない。export・CAR 化・IG-02 の試験の時に、検証済み object を 1 回読んで leaf をハッシュし、節点を下から組む。leaf のハッシュは独立なので並列に計算する。
  - seed / archive が CAR 配布を頻繁に行う場合に限り、節点 (合計 0.02 %) を `blocks.db` にキャッシュしてよい (いつでも捨てて作り直せる)。
- 不変条件: UnixFS root は同一性に使わない。同じ実体・同じプロファイルから違う root が出たら実装の欠陥 (vector で検出)。展開のパスは UnixFS の名前から取らない。
- 失敗時: 再計算した UnixFS が CAR の予告と合わなければ export を中止する (object の破損を疑い scrub を起こす)。
- 変更対象: 新 `content/unixfs.{hpp,cpp}`、`content/dag_pb.{hpp,cpp}`。置き換え対象: `synergos-net/src/content/chunker.rs` (平坦 DAG。移植しない)。
- 担保手段: ローカル検証ゲート (0 B、1 B、256 KiB ± 1、174 × 256 KiB ± 1 (2 段目の境界)、100 MiB の擬似乱数列で、kubo 生成の root と一致) + 記憶 (プロファイル名を CAR の付帯情報と IPC に出す)。

### 4.3 IPFS-M03 CAR の export / import

- 区分: 互換契約の変更 (SPEC-SY-ipfs-car、A)。対象: IG-02、IG-06、IG-07。フェーズ S1 (codec)、S2 (CLI)、S6 (オフライン seeding)。
- 目的: 標準ツールで読める形で版や実体を持ち出し、持ち込む。持ち込みは信頼できない入力として扱う。
- 契約 SPEC-SY-ipfs-car (正本: 本書):

  > Export writes CARv1 with exactly one root, blocks in depth-first pre-order (a block appears only after the parent that links to it), no duplicate blocks, and only CID36 blocks under `sy-unixfs-v1`; an optional sha2-256 profile recomputes the same DAG with sha2-256 for tools that lack BLAKE3 and is marked as an export-only artifact. CARv2 (CARv1 payload plus a sorted multihash index) is written only for local read-only archives. Import treats the file as untrusted input: header and section lengths are checked against SPEC-SY-decode-bounds maxima before allocation (header ≤ 64 KiB, section ≤ 1 MiB + 64 bytes, at most one root for project import); every block's multihash is verified before it is kept; a block not announced by an already-verified parent is rejected. Because a CAR carries no Bao outboard and the UnixFS root of a multi-leaf object is only asserted by the CAR, bytes written from a CAR are recorded in a separate **pending-whole-check** bitmap, never in the verified-group bitmap shared with SPEC-SY-txf2 and SPEC-SY-ipfs-file-stream; pending ranges are not served, not read through `ReadRange` or a VFS, and not counted as verified for resume of a TXF2 fetch. When the BLAKE3 of the whole object equals the identity CID, its Bao outboard is written and all pending ranges become verified at once; on mismatch every pending range is discarded. Only then does the object enter the object store. Project content is imported only when the root or each object matches a publisher-signed Head or manifest entry the importer already holds, and paths come from that manifest; a CAR never creates a path, a version or an unrequested object. Import of a CAR that answers no local want is refused. Export of project content requires the `read` role, is refused for roles without it, and emits `content.exported{project_ref, root, bytes}`.

- 仕組み:
  - export: `synergos content car export <project> [--version <manifest>] [--paths ...] [--profile sy-unixfs-v1|sha2-256] [--v2] -o x.car`。manifest からディレクトリ DAG、各実体から file DAG を作り、DFS 前順で流す。100 GB の実体は 256 KiB ずつ読みながら書き、RSS は節点 stack (最大 3 段 × 9 KB) と I/O バッファだけ。
  - import: `synergos content car import x.car --project <ref>`。(1) header を境界内で decode、(2) 各 section で CID36 (外部 CAR なら CIDv0 / sha2-256 も読むが、その場合は実体全体の BLAKE3 を計算して同一性 CID に換える)、(3) 期待 CID の stack と照合して書く、(4) 実体ごとに `.part` へ逐次書き、書いた範囲は「全体照合待ち」の bitmap に立てる。同時に実体全体の BLAKE3 と Bao outboard を計算する (DFS 前順なので leaf は先頭から順に届き、1 パスで済む)、(5) 全体の BLAKE3 が署名 manifest の項目 (= 同一性 CID) と一致したら、Bao outboard を書き、全体照合待ちの範囲を一括で検証済みにし、object store へ rename (TRANSFER-M02 と同じ単一書込)。不一致なら全体照合待ちの範囲をすべて捨てる、(6) 作業ツリーへの反映は IPFS-M07 の規則で行う。1 leaf だけの実体は leaf の CID が同一性 CID そのものなので、(3) の照合で全体照合も終わる。
  - 「未要求の受信ではない」条件: import は利用者のローカル操作で、対象は「手元の署名 manifest に載っていて、まだ object store に無い実体」(= wanted-set の要素) に限る。これにより SPEC-SY-pull-only-receive の「outstanding local want への答えだけを受ける」と同じ形になる。
  - 2 つの bitmap: 「検証済み」は Bao で照合した 16 KiB グループだけ (TXF2 と file stream が読む)。「全体照合待ち」は CAR から書いた範囲で、Bao の根拠が無い。全体照合待ちの範囲は配信せず、`ReadRange` と VFS にも返さず、TXF2 の再開でも未取得として扱う。TXF2 で既に検証済みの範囲を CAR import が流用するのはよい (Bao の根拠がある)。逆に、CAR の範囲は全体照合が通るまで TXF2 側に渡らない。
  - 再開: CAR import の中断時は、全体照合待ちの先頭範囲 (DFS 前順なので先頭からの連続範囲になる) と、直列化した BLAKE3 hasher の状態と Bao の部分木を `.synergos/incoming/<hex>.carstate` に保つ。再 import はその範囲の section を長さで読み飛ばし (ハッシュし直さない)、続きから照合する。
  - 用途 (運用): (a) 帯域の乏しい拠点への初回 clone をディスクで運ぶオフライン seeding、(b) 冷蔵保管 (S3 / テープ) への標準形式での書き出しと、Synergos が無くても kubo / go-car で取り出せる復旧性、(c) AI の学習基盤やゲームのビルド農場へのデータセット受け渡し、(d) 相互運用試験と障害解析。CAR は平文なので、保管先の暗号化は運用側の責務とし、custody / archive の保管形式 (SPEC-SY-envelope-encryption) は CAR にしない。
- 不変条件: 検証前のブロックを永続化しない。CAR 由来の範囲は全体照合が通るまで検証済みとして扱わない。署名源に無い実体を CAR から作らない。CAR から作業ツリーのパスを作らない。
- 失敗時: 境界超過は `decode.too_large`、ブロックの照合失敗は `car.block_mismatch{index}` で中止し、全体照合待ちの範囲と hasher の状態は再開用に残す。全体の BLAKE3 が同一性 CID と合わなければ `car.object_mismatch{cid}` で全体照合待ちの範囲を捨てる。export 中の object 不一致は scrub を起こす。
- 変更対象: 新 `content/car.{hpp,cpp}`、`content/dag_cbor.{hpp,cpp}` (部分集合)、CLI。置き換え対象: なし (新機能)。SPEC-SY-content-http の adapter は移植しない (§4.10 [変更提案 P4])。
- 担保手段: ローカル検証ゲート (kubo 生成 CAR の import、Synergos の export を kubo がオフラインで import して `cat` 一致、壊れた CAR の corpus を `fuzz/registry.json` に登録) + ランタイム強制。

### 4.4 IPFS-M04 TXF2 上のブロック交換 (Bitswap の意味の写像)

- 区分: 互換契約の変更 (SPEC-SY-ipfs-block-exchange、W。SPEC-SY-txf2 への [変更提案 P1] を伴う)。対象: CF-03、CF-04、IG-04。フェーズ S4 (P1 の契約は S0)。
- 目的: Bitswap 相当の機能を、受信側主導で境界の付いた TXF2 の上に置く。
- 写像:

| Bitswap | TXF2 (変更提案後) | 差分 |
|---|---|---|
| want-have (複数 CID) | `PROBE{req_id, project_ref, cids[≤ 256]}` | 新設 |
| have | `HAVE{req_id, cid, size, est_bps, serve_slots}` | `blake3` → `cid` |
| dont-have | `DONT_HAVE{req_id, cid}` | 新設。即答で送信元候補から外す |
| want-block (1 個) | `WANT{req_id, project_ref, cid, size, ranges, prio, flags}` | `cid`、`flags.sequential` を追加 |
| want-block (多数) | `WANT_MANY{req_id, project_ref, items[(cid, size)] ≤ 4096, Σsize ≤ 64 MiB}` | `cid`、合計の上限を明記 |
| block | `DATA{...}` | 変更なし |
| cancel | `CANCEL{req_id, code}` | 変更なし |
| (なし) | `RECEIPT` | 保持者への完了合図 (Bitswap に無い) |
| wantlist の push・未要求の block | 存在しない | SPEC-SY-pull-only-receive |
| provider 探索 (DHT) | HaveSet + directory + `PROBE` | 公開 DHT を使わない |

- 契約 SPEC-SY-ipfs-block-exchange (正本: 本書):

  > Block exchange between Synergos nodes is SPEC-SY-txf2; there is no separate Bitswap or BSW1 stream. Bitswap semantics map as follows: want-have is `PROBE{req_id, project_ref, cids[≤ 256]}`, answered per CID by `HAVE` or `DONT_HAVE{req_id, cid}`; want-block is `WANT` or `WANT_MANY`; cancel is `CANCEL`. Every request is scoped to one `project_ref` and is authorized in two steps. (1) If the requester's membership LCT does not grant `read` for that `project_ref`, the stream is refused at the `may()` check, before any body byte, with `RESET 0x5303 forbidden` and `peer.denied{peer_id, project_ref, op, reason}`, and the refusal counts toward the peer's behaviour score (SPEC-SY-hlo2-session-binding, security M03). (2) If the requester is a member but the CID belongs to no manifest or history version of that project held by the responder, the answer is `DONT_HAVE`, so existence outside the project is not revealed. Only codec raw (0x55) is requested on the peer wire; dag-cbor (0x71) only if SPEC-SY-manifest-v2 adopts IPLD entry chunks; dag-pb (0x70) never, because UnixFS nodes are derived locally. A receiver accepts a body only for an outstanding request whose CID and size come from a signed source, reserves space before the first body byte, caps the bytes of each request at the declared size (a `WANT_MANY` carries at most 4096 items whose declared sizes sum to at most 64 MiB, and its bytes are capped at that sum), and enforces both an idle timeout (default 30 s) and a per-request deadline proportional to size (default 60 s + size / 1 MiB/s); expiry cancels the request and keeps verified ranges.

- 仕組み:
  - 送信元の選び方は転送効率文書 TRANSFER-M08 のスコアと k ≤ 4 の stripe・endgame のまま。`DONT_HAVE` を受けたら、その CID についてその peer を除外し、HaveSet の次の照合まで戻さない。
  - 小ブロックの固定費: 1 MiB 未満の実体は `WANT_MANY` で束ねる。1 本は 4,096 件以下かつ宣言 size の合計 64 MiB 以下で、どちらか先に達した方で切る (16 KiB の実体なら 4,096 件、50 KiB なら 1,310 件)。応答は連結 stream 1 本。受信側は item ごとに Bao (DATA の `bao_slice`) と全体の BLAKE3 を照合してから永続化キューへ渡す。永続化は IPFS-M05 のバッチ単位。peer あたり同時の `WANT_MANY` は 2 本 (先行 1 本で回線を埋める)。
  - 複数送信元の swarm: 大きい実体は TRANSFER-M07 の stripe。`WANT_MANY` は item の集合を送信元ごとに分け (CID の hash で割り振り)、遅い送信元の残りは endgame で別の送信元へ回す。
  - 期限: 2026-12-11 指摘 1 (クライアントの期限なし) に対し、idle と総時間の 2 つの期限を全要求に必須とする。期限切れは `CANCEL{code: timeout}` で、検証済みの範囲は残す。
  - 予算: peer 単位・種別単位の stream 予算は security NR-2 の下限に従う。`PROBE` の 256 件・`WANT_MANY` の 4,096 件は decode 前に長さで検査し、`WANT_MANY` の宣言 size の合計 64 MiB は item を読みながら累積で検査する (SPEC-SY-decode-bounds)。
  - 非会員の扱い: 会員資格の判定は stream を開いた時点の `may()` で行い、本文を読まない。非会員は `PROBE` に対しても `DONT_HAVE` ではなく `RESET 0x5303` を受ける (security AT-SY-SEC-02 と同じ)。`DONT_HAVE` は会員にだけ返る。
- 不変条件: 未要求の本文は 1 バイトも永続化しない。非会員には本文の前で RESET する。会員にもプロジェクトの外の存在を答えない。要求の上限バイトは署名源の size で、保持者の申告ではない。
- 失敗時: 期限切れ・`DONT_HAVE`・検証失敗は送信元の除外と再スケジュール。全送信元が失敗したら wanted-set に残す (TRANSFER-M07 と同じ)。
- 変更対象: `synergos-net/native/` (TXF2 codec の CID36 化、PROBE / DONT_HAVE)、`synergos-core/native/` (受信状態、予約)。置き換え対象 (移植しない): `synergos-net/src/content/bitswap.rs`、`session.rs`、`store.rs` の `MemoryContentStore`。
- 担保手段: ランタイム強制 + ローカル検証ゲート (未要求本文の拒否 = security AT-SY-SEC-15、期限切れで検証済み範囲が残る試験、非会員の PROBE / WANT が本文前に `RESET 0x5303` と `peer.denied` になる試験 (AT-SY-SEC-02)、会員の他プロジェクト CID への PROBE が `DONT_HAVE` になる試験、IG-04 の計測)。

### 4.5 IPFS-M05 ローカル blockstore (object store の具体化)、ピンと GC

- 区分: 互換契約の変更 (SPEC-SY-ipfs-blockstore、A) + ネイティブ実装要件 (TRANSFER-M02 の具体化)。対象: CF-02、IG-04、IG-06。フェーズ S2。
- 目的: 内容アドレスの保管を 1 つの規則にまとめ、パス導出・ピン・GC・耐久化の一括を定める。
- 契約 SPEC-SY-ipfs-blockstore (正本: 本書):

  > The local store keeps whole objects under `.synergos/objects/<hh>/<hex>` and `<hex>.bao`, where `<hex>` is the lower-case hex of the 32-byte digest of a validated identity CID and `<hh>` its first two characters; no other input ever contributes to a store path. Small IPLD blocks (dag-cbor manifest chunks if adopted, cached dag-pb nodes) live in `.synergos/blocks.db` keyed by CID36 and are always rebuildable. UnixFS leaves are virtual: leaf *i* is the byte range of the object and is never stored separately. An object becomes visible only after its BLAKE3 equals the identity CID and its file and directory are durable; durability may be batched (one barrier per ≤ 200 objects or ≤ 500 ms, the TRANSFER-M04 commit batch), and an object is not served, referenced by `state.db` or materialized before its batch barrier completes. Objects are immutable and never hard-linked to user-editable files. GC is mark-and-sweep: the mark set is the union of current manifest entries, retained history versions, tag pins, SPEC-SY-retention-lock holds, displaced preimages within TTL, in-flight request pins and `.part` files within their age limit; unmarked objects are deleted only after a grace period (default 24 h) and never while a request pins them.

- 仕組み:
  - 配置は TRANSFER-M02 と同じ (`objects/<b3[0..2]>/<b3>`)。パスは `ContentId::digest()` → hex の関数 1 つからだけ作り、ファイル操作は root handle 相対 (SPEC-SY-path-policy の NR-3)。これで CF-02 (文字列 CID のパス化) は型の段階で起こらなくなる。
  - 耐久化の一括: バッチは TRANSFER-M04 の commit 単位と同じ 200 件か 500 ms (先に達した方)。値を変える場合は TRANSFER-M04 と同時に [変更提案] として出す。小さい object は `.part` に書いて閉じ、バッチの境界で各ファイルの flush (Windows は `FlushFileBuffers`、POSIX は `fdatasync`) と rename、ディレクトリの fsync を 1 回にまとめる。`state.db` への登録も同じバッチで commit する。一括が終わる前に電源断が起きても、未登録の `.part` は起動時に検証し直すか捨てる。
  - ピン (版の保持): 「どの版を保持するか」は history / archive の保持方針 (`docs/versioning-design.md` §3.5) と security の retention lock が決め、本書の GC はその集合を mark に使うだけ。history は object への参照 (`state.db` の `history` 行) で、コピーしない (TRANSFER-M02)。offload 済みの版は mark から外れ、object は削除されうる (外部から取り戻す経路は既存の `history fetch`)。
  - custody との関係: custody の保管は内容由来の秘匿キー `HMAC(project_key, blake3)` と封筒暗号 (SPEC-SY-envelope-encryption) で、本 blockstore とは別物。custody の保管名に CID を使わない。custody とのやり取りは SPEC-SY-custody-transfer-v2 / SPEC-SY-object-get の BLAKE3 で行い、CID 文字列は表示にだけ使う。
  - チャンク保管 (TRANSFER-M27) を持つ役割では、archive の保管がチャンク保管へ移っても、本 blockstore の規則 (検証してから見せる、GC の mark) は呼び手の側で同じ。
- 不変条件: store のパスは検証済み digest からだけ。見えている object は検証済みで耐久。ピンされた object を消さない。
- 失敗時: scrub の不一致は隔離して他の保持者から取り直す (TRANSFER-M02)。`blocks.db` の破損は作り直す。GC の mark 漏れは性質試験で検出する。
- 変更対象: `synergos-core/native/` (新 `objects/` の具体化、`blocks.db`、GC)。置き換え対象: `synergos-net/src/content/store.rs` の `FileContentStore`、`synergos-core/src/content_http/cache.rs`。
- 担保手段: ローカル検証ゲート (パス導出の property test、電源断の模擬で未検証 object が見えない試験、GC が pin・retention lock を消さない性質試験) + ランタイム強制。

### 4.6 IPFS-M06 ファイルストリーム (逐次再生と部分読み出し)

- 区分: 互換契約の変更 (SPEC-SY-ipfs-file-stream、A)。対象: IG-05。フェーズ S4 (IPC)。VFS の時期は ai-game 文書に従う。
- 目的: 大きな実体を、全体が届く前に先頭から使えるようにする (動画・音声の確認、モデルの先頭 header 読み、VFS の遅延展開)。
- 契約 SPEC-SY-ipfs-file-stream (正本: 本書):

  > A reader may open an object that is not yet complete. Reads are served only from 16 KiB groups already verified against the Bao tree of the identity CID; ranges written by a CAR import that are still pending the whole-object check (SPEC-SY-ipfs-car) are treated as unverified and are never returned. A read of an unverified range triggers or reprioritizes a TXF2 fetch of that range and blocks until it is verified or the reader's deadline passes. `WANT` with `flags.sequential` fetches ranges in ascending order with a read-ahead window of min(64 MiB, 25 % of the connection's receive window) instead of stripes; the scheduler still uses multiple sources by assigning consecutive windows. IPC exposes `OpenStream{cid}` → `ReadRange{handle, off, len ≤ 1 MiB − 4 KiB}` and `StreamStatus{verified_prefix, verified_bitmap_summary}` under SPEC-SY-ipc-v2 framing. Partially received objects are never materialized into the working tree; only a complete, verified object is.

- 仕組み: 受信の検証済み bitmap (TRANSFER-M07 の `.part` + 16 KiB bitmap) を読み手と共有する。CAR import の「全体照合待ち」bitmap は読み手に見せない。`ReadRange` の応答は `.part` の検証済み範囲からの読み出し。先読み窓: 受信窓は peer 予算 (security NR-2、64 MiB) で clamp されるので、既定の min(64 MiB, 受信窓の 25 %) は実質約 16 MiB になる。窓の中で消費速度に合わせて広げる。`ReadRange` の `len` 上限 1 MiB − 4 KiB は、応答が IPC frame の 1 MiB payload (SPEC-SY-native-framing) に header ごと収まるための値。VFS (ProjFS / FUSE、ai-game 文書) は同じ API を使う。
- 不変条件: 未検証のバイトを誰にも返さない。作業ツリーに現れるのは完全で検証済みの実体だけ。
- 失敗時: 期限切れは `ReadRange` に `timeout` を返し、取得は続ける。送信元が尽きたら `unavailable`。
- 変更対象: `synergos-core/native/` (stream handle、bitmap 共有)、`synergos-ipc/native/` (IPC v2 の新 request)。
- 担保手段: ローカル検証ゲート (IG-05 の計測、未検証範囲と全体照合待ち範囲の読みが返らない試験、逐次モードの順序試験)。

### 4.7 IPFS-M07 作業ツリーへの反映と未 publish 編集の保護

- 区分: 互換契約の変更 (SPEC-SY-ipfs-materialize、W)。対象: CF-05 (2026-12-11 指摘 3)。フェーズ S4 (security P4 と同時)。
- 目的: 受信した版で、利用者がまだ publish していない編集を上書きしない。
- 契約 SPEC-SY-ipfs-materialize (正本: 本書):

  > A verified object is written into the working tree only if the current file at that path is in a known state: absent, or matching the SPEC-SY-local-index row of the last version this node published or materialized (same stat tuple and, when the row is not trusted, the same BLAKE3 after re-hashing). If the file differs from that state, it holds unpublished edits: the incoming version is staged as a conflict (`.synergos/conflicts/<path-hash>/<version>`, path from the signed manifest) and the user's file is left untouched; no automatic merge is attempted. A replace that is allowed first moves the displaced bytes per SPEC-SY-displaced-preimage. The write uses the single durable-write primitive and handle-relative operations of SPEC-SY-path-policy, and the check and the replace are bound to the same open handle, so a concurrent edit between them aborts the replace.

- 仕組み: 反映直前に、作業ファイルの handle を開き、索引の行と照合し、同じ handle の上で退避 (rename) と置換を行う。照合が通らなければ衝突として staging し、IPC の event と `status` で知らせる (`docs/versioning-design.md` §0 の「衝突は通知し、ローカル版を保持」の C++ 版)。
- 不変条件: 未 publish の編集は、利用者の操作なしに消えない。衝突の staging は作業ツリーの外。
- 失敗時: 照合と置換の間に変更があれば置換を中止して衝突にする。
- 変更対象: `synergos-core/native/` (受信パイプラインの最終段)。置き換え対象: `synergos-core/src/exchange/mod.rs:764-769, 795` 相当。
- 担保手段: ローカル検証ゲート (未 publish 編集のあるファイルへの受信で内容が保たれる試験、照合と置換の間の競合試験) + ランタイム強制。

### 4.8 IPFS-M08 golden vector と相互運用試験の置き場

- 区分: 運用 + ローカル検証ゲート。フェーズ S0 (vector)、S1 以降 (試験)。
- 内容: `spec/vectors/ipfs/` を新設し、`cid/` (正常と不正の二進・文字列)、`unixfs/` (§4.2 の境界サイズの入力の種と期待 root)、`car/` (Synergos export、kubo export、壊れた CAR)、`bao/` (Rust `bao-tree` 生成の 16 KiB グループ outboard と範囲 slice) を置く。各ディレクトリの README に生成器の版・コマンド・バイナリのハッシュを書く。kubo はオフライン (`ipfs init --profile=test` 相当、`Routing.Type=none`、bootstrap 空、要確認) で動かす。Revisor のケースは commit 済みの vector だけを読み、kubo もネットワークも要らない。
- 契約の追加は無い (SPEC-SY-content-identity の vector 置き場 `spec/vectors/content-identity/` と並べる)。

### 4.9 [変更提案 P1] SPEC-SY-txf2 の CID36 化と frame の追加

転送効率文書 §4.7 の SPEC-SY-txf2 に対する差分案。判断者は neco (契約の登録簿の所有者)。`synergos/2` はまだ出荷前なので、caps bit を足さず TXF2 の初版の定義に畳み込む。

- `WANT`・`WANT_MANY`・`HAVE`・`RECEIPT` の `blake3[32]` を `cid[36]` (SPEC-SY-ipfs-cid の CID36) に置き換える。費用は item あたり 4 バイト (`WANT_MANY` 4,096 件で 16 KiB)。利点: 同じ 36 バイトが CAR・ログ・IPC・HTTP で使え、IQ2 採用時に dag-cbor の manifest chunk も同じ frame で取れる。decoder は先頭 4 バイトを許可表 (`01 55 1e 20`、IQ2 採用時は `01 71 1e 20` も) と照合するだけで、可変長の解析は要らない。
- `PROBE{req_id, project_ref, cids[≤ 256]}` と `DONT_HAVE{req_id, cid}` を足す (現行文面は `HAVE` が「source probe に答える」とあるが probe の frame が定義されていない)。
- `WANT` に `flags u8` を足し、bit 0 を `sequential` (IPFS-M06) とする。
- `WANT_MANY` に「宣言 size の合計 ≤ 64 MiB」を足す (現行文面は件数 ≤ 4096 だけで、1 MiB 未満 × 4,096 件 ≈ 4 GiB まで 1 要求で許してしまい、受信前の予約単位として大きすぎる)。
- 差分を当てた後の文面 (該当部分のみ):

  > `WANT{req_id u32, project_ref[16], cid[36], size u64, ranges[(off u64, len u64)] ≤ 64, prio u8, flags u8}`; `WANT_MANY{req_id, project_ref, items[(cid[36], size)] ≤ 4096, with Σ size ≤ 64 MiB}` …; `PROBE{req_id, project_ref, cids[36][] ≤ 256}` answered per CID by `HAVE{req_id, cid, size, est_bps u32, serve_slots u8}` or `DONT_HAVE{req_id, cid}`; … `RECEIPT{req_id, cid, verified_bytes u64, status}` … `cid` is a CID36 per SPEC-SY-ipfs-cid; its digest is the SPEC-SY-content-identity value.

- 波及: SPEC-SY-pull-only-receive の文言「whose `(project_ref, blake3, size)` equals」は、CID36 の digest が blake3 と同じなので変更不要。SPEC-SY-range-plan の `want_blake3` / `have_blake3` は表記をそのままにしてよい (plan は CID36 を運ぶ必要がない)。

### 4.10 その他の [変更提案]

- **[変更提案 P2] SPEC-SY-content-identity への追記** (判断者 neco): 末尾に「Its CID form is the identity CID of SPEC-SY-ipfs-cid (`CIDv1(raw, blake3-256)`); the 32-byte digest is the same value.」を足す。値も規則も変えない追記。
- **[変更提案 P3] SPEC-SY-manifest-v2 の entry chunk を DAG-CBOR にする** (IQ2、判断者 neco と Curare 担当): 約 64 KiB の entry chunk を DAG-CBOR の list `[{path, size, blake3, mode}]` で符号化し、chunk 間の木を CID link で結び、`manifest_root` を dag-cbor の CID36 とする。`manifest.json` (git の成果物) は format 2 のまま。採用すれば manifest を CAR に同梱でき、`DIFF_REQ` の部分木を TXF2 で取れる。SPEC-CU-collection-version が同じ符号化を使うので Curare 側の変更になる。
- **[変更提案 P4] SPEC-SY-content-http を C++ へ移植しない** (判断者 neco): Rust adapter は現行のまま凍結し、C++ では custody v2 (SPEC-SY-custody-transfer-v2、SPEC-SY-object-get) と CAR (IPFS-M03) が置き換える。吸収する不変条件: 独立に信頼した root (= 署名 manifest)、永続化前の検証、検証済みの範囲を残す再開、出力先を壊さない公開、資格を引数や出力に出さない。adapter の `blake3-<hex>` CID と MessagePack ChunkDag は IPFS 形式と互換でないので、C++ はこれを読まない。
- **D-T01・D-T02・D-T03 そのものの変更は無い。** TRANSFER-M02 は SPEC-SY-ipfs-blockstore で具体化し、DESIGN §15.1 の固定 256 KiB chunker の superseded は維持する (UnixFS の 256 KiB leaf は CDC の代わりではなく export の表現)。

### 4.11 他 2 文書との境界

- **通信手段の層 (`redesign-cpp-transports.md`)** に求めること:
  1. TXF2 と SYNC を、QUIC・TCP+TLS 1.3・WebSocket・WebTransport・WebRTC DataChannel のどれでも同じ frame で運べる「多重化された順序付き信頼 stream」の抽象。QUIC 以外での多重化 (stream ごとの id、窓、reset) の方式は transport 側が持つ。
  2. DataChannel のメッセージ長上限 (ブラウザーで 256 KiB 前後、要確認) に対し、1 MiB の DATA frame を分割して運ぶのは transport 層の責務で、TXF2 は frame 長を変えない。
  3. stream の reset とアプリエラー符号 (`0x5304` など) の写像を全 transport で定義すること (未要求本文の reset が「1 バイトも永続化しない前」に効くため)。
  4. LAN 直結・ローカル転送で、同一ホスト・同一ボリュームの場合に object を reflink / handle の受け渡しで済ませる経路を持つなら、その経路でも本書の「検証してから見せる」を省かないこと (digest の照合は省けない)。
  5. HTTP 系 (SPEC-SY-object-get、IQ6 の CAR 応答) をどの transport の上で提供するか。
- **C++ 全体構成 (`redesign-cpp-architecture.md`)** に求めること:
  1. (overview §2 B6 で決着) 本書の codec 群 (cid、multihash、multibase、varint、dag_pb、dag_cbor、unixfs、car、bao、murmur3) は I/O を持たない L1 `synergos_cid` (`synergos-core/native/content/codec/`) に、blockstore・materialize・file stream・TXF2 の受信状態は L4 `synergos_content` (`synergos-core/native/content/`) に置く。本書の「変更対象」に書いた `content/` 配下のファイルはこの割り付けで読む。net (L3)・custody・chunkstore は L1 に依存してよく、L1 は上位に依存しない。
  2. (overview §2 B6 で決着) BLAKE3 の FetchContent はルートの 1 か所に置き、L1 の各 target と custody の digest 層がそれを link する。取込は全体構成文書の SPEC-SY-arch-dependency-intake (URL + SHA-256、`FETCHCONTENT_FULLY_DISCONNECTED` での再現、承認行と登録) に従う。
  3. (overview §3 で決着) フェーズは §5 の S 番号の表のとおり。TXF2 の CID36 化 (P1) は S0 で TXF2 の初版に畳み込む。
  4. Rust の `synergos-net/src/content/` と `synergos-core/src/content_http/` の退役時期 (Rust には新機能を入れないオーナー決定 6 の適用)。

## 5. 実装ステップ・影響範囲・ロールバック方針

段の番号は統合フェーズ (`spec/plan/redesign-cpp-overview.md` §3 の S0〜S8。正本は architecture §6.2) に揃える。本書独自の段番号は持たない。

| S | 内容 | 前提 | 完了条件 |
|---|---|---|---|
| S0 文書・ゲート | 契約 (SPEC-SY-ipfs-*) と P1 の差分を契約の登録簿へ提出し、TXF2 の初版に畳み込む。`spec/vectors/ipfs/` の生成 (kubo・bao-tree、オフライン。HAMT 閾値の確定手順を含む、IPFS-M08) | IQ1、IQ4、IQ8 の回答 | vector が commit され、Revisor ケースが vector 自己試験で緑 |
| S1 基盤と codec | IPFS-M01 (CID36、`ForeignCid`)、M02 (UnixFS 派生ビュー)、M03 (CAR) の codec を L1 `synergos_cid` に実装 (multibase、varint、dag-pb、DAG-CBOR 部分集合、Bao、murmur3)。全 decoder を `fuzz/registry.json` に登録 | BLAKE3 の FetchContent の審査 | vector 全一致、fuzz 30 秒 / target で crash 0 |
| S2 ローカル専用 daemon | blockstore の局所部分 (IPFS-M05: パス導出、一括耐久化、`blocks.db`、ピンと GC)。CAR export / import の CLI (ローカル操作。import は object store までで、作業ツリーへの反映は S4 の M07 から) | S1 | IG-03、IG-06 (パス)、IG-07、§6.2 の試験 2・8・10・11・13・14・15 |
| S4 peer データプレーン (flag day) | IPFS-M04 (TXF2 上の交換: CID36 / PROBE / DONT_HAVE、2 段の認可、期限と予約)、M06 (ファイルストリームと IPC)、M07 (作業ツリーへの反映) | 転送効率文書 M02・M04・M07 の C++ 実装、security M03 | IG-04、IG-05、IG-06、§6.2 の試験 1・3〜7・12 |
| S6 トポロジ | CAR によるオフライン seeding の運用手順、冷蔵保管への CAR 書き出し (任意) | S2 の CAR CLI | 運用文書と 1 拠点での実地確認、IG-02 の実地確認 |
| (S6 以降、IQ6 採用時) | HTTP の CAR 応答 (範囲付き) | SPEC-SY-object-get の C++ 実装 | edge からの CAR 取得の再開試験 |

- 影響範囲: 新しい codec と CLI、TXF2 の frame。保存形式の変更は無い (objects の配置は TRANSFER-M02 と同じ)。manifest format 2 は IQ2 を採らない限り変わらない。
- 互換と移行: TXF2 は `synergos/2` の初版で CID36 を持つので、組織単位の flag day (転送効率文書 §5.2) に乗る。Rust ノードは BSW1・TXFR v1 を使い続け、C++ ノードとは content を交換しない (flag day の前提)。
- ロールバック: flag day 後の巻き戻し (転送効率文書 §5.3) は object store の配置が同じなので、本書の追加で巻き戻しの手順は増えない。CAR は追加機能で、無効化しても保存データに影響しない。`blocks.db` は捨ててよい。

## 6. 検証計画

### 6.1 golden vector

| 種類 | 入力 | 期待値の出所 |
|---|---|---|
| CID | raw / dag-pb / dag-cbor × BLAKE3 の正常例、CIDv0、sha2-256、identity、長さ違い、varint の非最短形、base32 の大文字 | go-cid / js-multiformats で生成した期待値 (要確認: どちらを正とするかは IQ8 と同時に決める) |
| Bao | 0 B、1 B、16 KiB ± 1、1 MiB、128 MiB 境界、範囲 slice | Rust `bao-tree` (16 KiB グループ) で一度生成 |
| UnixFS | 0 B、1 B、256 KiB ± 1、174 × 256 KiB ± 1、100 MiB の擬似乱数列 | 固定版 kubo (`--cid-version=1 --raw-leaves --chunker=size-262144 --hash=blake3`、要確認) の root |
| CAR | Synergos export (ファイル、10,000 ファイルのディレクトリ)、kubo export、壊れた CAR (長さ詐称、順序違反、未予告ブロック、重複、root 2 個) | kubo の `dag import` / `dag export` (オフライン) |

### 6.2 機能の受入条件

| # | 試験 | 合格条件 |
|---|---|---|
| 1 | 未要求の DATA / WANT_MANY の余分な item | 永続化 0 バイト、`receive.rejected{unsolicited}` |
| 2 | 不正 CID (パス区切り、`..`、NUL、長さ違い) を PROBE / WANT / CAR / IPC に入れる | store 外のファイル操作 0、型付きエラー |
| 3 | 応答が宣言 size を超える、frame 長の詐称 | 確保前に切断 (`decode.too_large`) |
| 4 | idle 30 秒で応答しない送信元 | `CANCEL{timeout}`、検証済み範囲は保持、別送信元で完了 |
| 5a | プロジェクト P の会員資格が無い peer が P の `PROBE` / `WANT` / `WANT_MANY` を開く | 本文の 1 バイト目より前に `RESET 0x5303 forbidden` と `peer.denied`、挙動点数が加算される (security AT-SY-SEC-02 と共通) |
| 5b | P の会員が、P のどの版にも無い CID (別プロジェクトの実体) を `PROBE` / `WANT` する | `DONT_HAVE`、存在を漏らさない |
| 6 | 未 publish 編集のあるファイルへの受信 | 内容が保たれ、衝突として staging される |
| 7 | 照合と置換の間の同時編集 | 置換中止、衝突に回る |
| 8 | バッチ耐久化中の電源断模擬 | 再起動後、未検証の object が見えず、`state.db` に未耐久の行が無い |
| 9 | Synergos の CAR を kubo が読む / kubo の CAR を Synergos が読む | 元バイトと完全一致 (IG-02) |
| 10 | 署名 manifest に無い実体を含む CAR の import | その実体を作らない、パスを作らない |
| 11 | 100 GB 実体の CAR import を 50 % で中断 → 再開 | 全体照合待ちの先頭範囲をハッシュし直さない、RSS ≤ 256 MiB (IG-07) |
| 12 | 逐次モードの再生 | 最初の検証済みバイト ≤ 1 RTT + 2 frame、未検証範囲の読みは返らない (IG-05) |
| 13 | GC | pin・retention lock・進行中の要求・TTL 内の displaced preimage を消さない (性質試験) |
| 14 | CAR export の権限 | `read` の無い主体は拒否、許可時は `content.exported` が出る |
| 15 | 大きい実体の CAR で、各ブロックは自己整合するが UnixFS root が偽 (全体の BLAKE3 が同一性 CID と違う) | import 中も後も `ReadRange`・VFS・配信・TXF2 の検証済み bitmap に CAR 由来の範囲が出ない。全体照合で `car.object_mismatch`、全体照合待ちの範囲が捨てられ、object store に入らない |

### 6.3 性能の受入条件

IG-03〜IG-05、IG-07 を計測プロファイル `lan` と `wan100` で測る。小ファイルの試験は Windows (NTFS) と Linux (ext4) の両方で行い、Windows の値を合否に使う (ファイル作成が律速のため)。計測環境は転送効率文書 §6.3 と共有する。

## 7. 未決事項と判断者

| Q | 問い | 判断者 | 本書の既定 |
|---|---|---|---|
| IQ1 (決定済み 2026-12-13: 推奨案を採る。`redesign-cpp-overview.md` §0.1) | [変更提案 P1] TXF2 の `blake3[32]` → `cid[36]` と `PROBE` / `DONT_HAVE` / `flags.sequential` の追加を TXF2 初版に入れるか | neco (契約の登録簿の所有者) | 入れる。不採用なら wire は blake3 のまま、CID36 は表示と CAR だけで使い、PROBE / DONT_HAVE だけを足す |
| IQ2 | [変更提案 P3] manifest v2 の entry chunk を DAG-CBOR にし `manifest_root` を CID にするか | neco + Curare 担当 (SPEC-CU-collection-version) | 採らない (B)。UnixFS ディレクトリは export 時に派生 |
| IQ3 | UnixFS の leaf を 256 KiB (kubo 既定) にするか 1 MiB にするか | neco | 256 KiB。1 MiB なら節点は 1/4 だが kubo 既定の root と一致しなくなる |
| IQ4 | kubo との互換の水準: BLAKE3 の CAR を kubo が読めれば足りるか、sha2-256 の export を既定にするか | neco | BLAKE3 を既定。kubo の BLAKE3 対応が vector で否定されたら sha2-256 export を既定に切り替える |
| IQ5 | 極小ファイル (≤ 4 KiB) を個別ファイルにせず `blocks.db` に置くか (ファイル作成費の削減。作業ツリーには結局書く) | neco (計測後) | 置かない。IPFS-M05 の一括耐久化で IG-04 を満たせない時に再検討 |
| IQ6 | SPEC-SY-object-get の系列に CAR 形の応答 (`Accept: application/vnd.ipld.car`、範囲付き) を足すか | neco | S6 で判断。それまで CAR は CLI のローカル操作だけ |
| IQ7 | CAR export を security イベントとして扱う範囲 (`read` で足りるか、`history` 版の export に追加の step-up を要るか) | security 担当 | `read` 必須、`content.exported` を出す。step-up は求めない |
| IQ8 | Bao を C++ で自前実装するか、Rust `bao-tree` を FFI で使うか (オーナー決定 6 と C++ 移行の方針) | neco | 自前実装。Rust は vector 生成にだけ使う |
| IQ9 | vector 生成に使う kubo の版と実行場所 (オフラインの隔離環境) | 運用担当 | 実装時点の最新安定版を固定し、ネットワーク無効の使い捨て環境で一度だけ生成 |
| IQ10 | 他 2 文書との境界 (§4.11): codec ライブラリの置き場と依存の向き、DataChannel での frame 分割の責務 | — | overview §2 で決着 |

## 8. 参考資料

1. CID 仕様: https://github.com/multiformats/cid
2. multihash: https://github.com/multiformats/multihash
3. multicodec の表: https://github.com/multiformats/multicodec/blob/master/table.csv
4. multibase: https://github.com/multiformats/multibase
5. CARv1: https://ipld.io/specs/transport/car/carv1/
6. CARv2: https://ipld.io/specs/transport/car/carv2/
7. dag-pb: https://ipld.io/specs/codecs/dag-pb/spec/
8. DAG-CBOR: https://ipld.io/specs/codecs/dag-cbor/spec/
9. UnixFS: https://specs.ipfs.tech/unixfs/
10. Bitswap: https://specs.ipfs.tech/bitswap-protocol/
11. Trustless gateway (CAR の `order=dfs`、`entity-bytes`): https://specs.ipfs.tech/http-gateways/trustless-gateway/
12. kubo: https://github.com/ipfs/kubo
13. BLAKE3 (公式 C 実装を含む): https://github.com/BLAKE3-team/BLAKE3
14. Bao 仕様: https://github.com/oconnor663/bao/blob/master/docs/spec.md
15. bao-tree (チャンクグループ): https://docs.rs/bao-tree
16. 転送効率文書 §8 の資料 (Xet、fastcdc、quinn ほか) は本書でも前提とする
