# Synergos C++ 再設計 — 3 文書の索引と境界の決着

- 作成日: 2026-12-13
- 対象: Synergos main @ de7300a
- 位置づけ: C++ への作り直しで新しく書いた 3 文書の入口。3 文書の境界の決着と、1 本にまとめたフェーズ表・未決事項を置く。契約の正本は各文書にあり、本書は契約を定義しない。

## 0. 前提となる決定 (2026-12-13、利用者)

1. Synergos は Rust から C++20 へ作り直す (`spec/plan/cpp-migration.md` の継続)。
2. 通信手段は QUIC に次の 4 つを加える。
   - TCP + TLS 1.3
   - WebSocket / WebTransport
   - WebRTC DataChannel
   - LAN 直結 (mDNS) と同一機内のローカル転送
3. 内容は IPFS の形式を採る。
   - 採るもの: CIDv1、multihash (BLAKE3)、UnixFS / DAG、CAR、Bitswap 相当の交換。
   - 採らないもの: 公開 IPFS 網と公開 DHT にはつながない。
   - 会員と名簿の正本は Cernere のまま。

既存のオーナー決定 (2026-10-23 の 1〜9 と、ai-game 文書の決定 10) はそのまま有効である。各文書で既存の契約を変える必要がある箇所は、[変更提案] として差分で書いている。

## 0.1 決定済みの問い (2026-12-13、利用者)

| 問い | 決定 |
|---|---|
| AQ1 実行器 | standalone Asio + C++20 coroutine を採る |
| TQ1 QUIC スタック | ngtcp2 (+ OpenSSL 3.5 の QUIC API) で確定する。msquic への切替は XP1b の計測で TG-01 / TG-03 を満たさない場合に限り、改めて判断する |
| IQ1 TXF2 の内容 ID | TXF2 の `blake3[32]` を `cid[36]` (CID36) に置き換え、`PROBE` / `DONT_HAVE` / `flags.sequential` を TXF2 の初版に含める (ipfs の変更提案 P1) |

## 1. 文書と新設契約

| 文書 | 内容 | 新設した契約 |
|---|---|---|
| `spec/plan/redesign-cpp-architecture.md` | 実行ファイルとライブラリの層 (L0〜L7)、非同期実行 (Asio + coroutine)、UI の方針、依存の取込規則、Rust からの対応表、統合フェーズ S0〜S8、検証基盤 | SPEC-SY-arch-layering、-structured-concurrency、-ui-boundary、-dependency-intake、-cutover、-evidence |
| `spec/plan/redesign-cpp-transports.md` | Transport / Connection / Stream の抽象、TCP+TLS 上の多重化 SMX1、carrier ごとの HLO2 の束縛、経路選択、同時 dial の解決、上限、mDNS、ローカル転送、web peer | SPEC-SY-transport-stream-semantics、-smx、-session-profiles、-webrtc-binding、-path-selection、-session-dedup、-limits、-lan-discovery、-local、-web-peer |
| `spec/plan/redesign-cpp-ipfs-content.md` | CID36 (BLAKE3 の CIDv1)、UnixFS 派生ビュー、CAR、TXF2 上のブロック交換、blockstore、ファイルストリーム、作業ツリーへの反映 | SPEC-SY-ipfs-cid、-unixfs-profile、-car、-block-exchange、-blockstore、-file-stream、-materialize |

## 2. 境界の決着

| # | 論点 | 決着 |
|---|---|---|
| B1 | Bitswap 相当を新しい stream にするか、TXF2 にするか | TXF2 の上に置く (SPEC-SY-ipfs-block-exchange)。BSW1 は復活させない。要求はすべて `project_ref` に縛り、本体より前に 2 段で検査する。(1) その `project_ref` の会員資格 (`read`) が無い peer は、security M03 / AT-SY-SEC-02 のとおり `may()` の段階で RESET `0x5303 forbidden` とし、`peer.denied` を出す。(2) 会員だが CID がそのプロジェクトに無い場合は `DONT_HAVE` を返し、プロジェクトの外の存在を明かさない。TXF2 の stream 種別には M21 の `abuse-policy.yaml` の行が掛かる。 |
| B2 | 実行器と公開型 | standalone Asio + C++20 coroutine (architecture AQ1)。transports の TQ11 は AQ1 に統合した。コルーチンの型は L0 の `synergos::exec::task<T>` (`asio::awaitable<T>` の別名) と `synergos::result<T>` に揃える。Asio を公開ヘッダに出してよいのは `synergos_exec` だけで、他の層の公開インタフェースは第三者の型を直接出さない (SPEC-SY-arch-layering の例外として明記)。バッファは span ではなく所有型で渡し、acceptor は `task_scope` を受け取る (SPEC-SY-arch-structured-concurrency)。 |
| B3 | 同一機内の転送 | 1 node = 1 プロセスを正とする (seed・archive・chunk-store は同じプロセスの mode か library)。UI と daemon の間は局所 IPC で、S2 に置く。「同一機内の peer 転送」は、同じ機械・同じ OS ユーザーの別 node_id 同士の転送 (例: デスクトップのノードと AI エージェント用のノード) で、通常の PeerSession として HLO2・会員資格ゲート・dedup を通す。これは S4 (XP2) に置く。同じ node_id 同士の接続は存在しない。digest の照合は省かない。 |
| B4 | frame の大きさ | TXF2 の DATA frame (最大 1 MiB) は stream の上のバイト列として運ぶ。carrier の上限 (SMX1 と WebRTC は 256 KiB) に合わせた分割は transport 層の責務で、上位は carrier を知らない (SPEC-SY-transport-stream-semantics)。 |
| B5 | エラー符号 | stream の reset とアプリエラー (`0x5304`、`0x5305`、仮の `0x5310`/`0x5311`) は全 carrier で同じ値に写像する。値の確定は security Q-SY-1 と transports TQ7 で一緒に行う。 |
| B6 | codec の置き場と依存の向き | CID、multihash、CAR、dag-pb の部分集合は L1 `synergos_cid` (`synergos-core/native/content/codec/`) に置く。net (L3) と custody・chunkstore は L1 に依存してよい。L1 は上位に依存しない。BLAKE3 公式 C 実装の FetchContent はルートの `CMakeLists.txt` の 1 か所に置き、L1 の各 target と custody の digest 層がそれを link する。CAR import が受ける CIDv0 / sha2-256 は `ForeignCid` 型として分け、store と wire には入れない。 |
| B7 | ライセンス | libdatachannel と libjuice の MPL-2.0 は 1 つの問いにまとめる (architecture AQ8 = transports TQ12)。 |
| B8 | OpenSSL のピン留め | transports は OpenSSL 3.5 LTS を source からビルドしてピン留めする (Perl と NASM が要るので `SYNERGOS_DEPS_PREFIX` での事前ビルドを必須にする)。1 プロセスに版の違う libcrypto を 2 本入れないため、custody も含めて取り込みを揃えるか (TQ2)、custody の digest を BLAKE3 と自前の SHA-256 に寄せるかを、S3 の着手前に決める。 |
| B9 | Bao の実装 | C++ で自前実装する。Rust の `bao-tree` を FFI で使う案は、Rust を退役させる方針と合わないので採らない (ipfs IQ8 の推奨と同じ)。 |
| B10 | 旧 content-http | Rust の `content_http` は C++ へ移植しない。検証の不変条件 (wire 長、sha256、展開後の上限、BLAKE3、DAG の閉包) は SPEC-SY-ipfs-block-exchange と SPEC-SY-ipfs-car に引き継ぐ (ipfs の変更提案 P4)。 |
| B11 | CAR の検証状態 | CAR から取り込んだバイトは、TXF2 の 16 KiB 検証 bitmap とは別の「全体照合待ち」として持つ。全体の BLAKE3 が identity と一致するまで、ReadRange・VFS・作業ツリーに出さない。 |
| B12 | フェーズの切り出し | transport 抽象と TCP+TLS は XP1a として S3 の前に置く (control と custody の HTTP が使う)。QUIC と HLO2 は XP1b として S4 に置く。directory の `site_beacon_key` は S3 (control) で入れる。 |

## 3. 統合フェーズ (S0〜S8)

architecture §6.2 の表が正本である。ここには、通信と IPFS の各フェーズがどの S に入るかだけを示す。

| S | 通信 (transports) | IPFS (ipfs-content) |
|---|---|---|
| S0 文書・ゲート | XP0 (契約、vector、依存の承認) | 契約、golden vector の置き場 (IPFS-M08) |
| S1 基盤と codec | XP1a の前半 (transport 抽象) | IPFS-M01 (CID36)、M02 (UnixFS 派生ビュー)、M03 (CAR) の codec と fuzz 登録 |
| S2 ローカル専用 daemon | — | blockstore の局所部分 (IPFS-M05 の保管と GC) と CAR の CLI (import は object store まで) |
| S3 custody と control | XP1a の後半 (TCP+TLS、OpenSSL のピン留め) | — |
| S4 peer データプレーン (flag day) | XP1b (QUIC と HLO2)、XP2 (TCP+TLS、LAN、ローカル転送) | IPFS-M04 (TXF2 上の交換)、M06 (ファイルストリーム)、M07 (作業ツリーへの反映) |
| S6 トポロジ | XP3 (WSS と relay の下層)、XP4 (WebRTC と web peer)、XP5 (WebTransport、条件付き) | CAR のオフライン seeding |

TXF2 の CID36 化 (ipfs の変更提案 P1) は、flag day 前の S0 で TXF2 の初版に畳み込む。そうすれば 2 回目の flag day は要らない。

## 4. 未決事項 (3 文書の統合)

重複した問いは 1 つにまとめた。判断者は特に断らない限り neco である。

| 問い | 内容 | 出典 |
|---|---|---|
| デスクトップの外殻 | Tauri を残すか、C++ の外殻に替えるか | AQ2 |
| 検証ホスト | Linux / macOS の実行時検証をどこで行うか | AQ4 |
| ビルド予算 | 25 分 / 8 GiB で確定するか | AQ5 |
| S2 の使用範囲 | S2 の daemon を実プロジェクトで使ってよいか | AQ6 |
| MPL-2.0 | libdatachannel を受け入れるか | AQ8 (TQ12 を統合) |
| OpenSSL | custody もピン留めに揃えるか、custody の digest を BLAKE3 と自前の SHA-256 に寄せるか (S3 の前に決める) | AQ12 = TQ2 |
| WebRTC | native 同士の WebRTC を既定で有効にするか | TQ3 |
| ブラウザ参加者 | web peer を作るか (Cernere と共同) | TQ4 |
| WebTransport | 作るか | TQ5 |
| manifest | manifest v2 を DAG-CBOR にするか (Curare と共同) | IQ2 |
| leaf の大きさ | UnixFS の leaf を 256 KiB にするか 1 MiB にするか | IQ3 |
| kubo 互換 | kubo との互換をどの水準にするか | IQ4 |

ほかの問い (AQ3、AQ7、AQ9〜AQ11、TQ6〜TQ10、IQ5〜IQ7、IQ9) は各文書の表にある。ipfs IQ10 (他 2 文書との境界) は本書 §2 で閉じた。

## 5. 次の一手

1. 3 文書と本書を Revisor の 1 PR で取り込む (S0 の文書部分)。
2. S1 の着手に要る 3 つの問い (実行器・QUIC スタック・TXF2 の CID36 化) は §0.1 で決定済み。S3 の前に AQ12 (OpenSSL の揃え方) を決める。
3. S1 は architecture §6.6 の系列に分けて、複数セッションで並行に進める。
