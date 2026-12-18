# AI Stack-chan Ex FW要求仕様書

## 目的と適用範囲

コミュニケーションロボット向けFWの要求を定める。初版は既存のREADMEと利用ガイドで明示された範囲を整理する。実現方法と検証方針は[機能設計書](fw_design/fw_design.md)で管理する。

## 要求と受入条件

| ID | 要求 | 受入条件 | 根拠 |
| --- | --- | --- | --- |
| REQ-001 | Core2、CoreS3、AtomS3R + Atomic Echo Baseを対象とする。 | 各対象の基本構成でビルド・起動できる。 | [README](../../README.md#開発環境) |
| REQ-002 | STT・LLM・TTSのWeb APIを連携する音声会話を利用できる。 | 発話を入力し、回答を音声で聞ける。 | [基本的な利用方法](../../doc/basic_usage.md) |
| REQ-003 | 対応するModule LLM構成ではSTT・LLM・TTSをローカル処理できる。 | 外部AIサービスへ接続せず発話から音声応答まで成立する。 | [Module LLM](../../doc/module_llm.md) |
| REQ-004 | 対応するRealtime API構成では音声を直接送受信して会話できる。CoreS3のGPT-Liveでは、音声入力を受け付けている間は `Listening...` を継続表示する。 | 対応サービスで音声入力に対する音声応答を受信・再生できる。CoreS3のGPT-Liveで応答音声の再生中も表示が消えず、セッション停止後に待機表示に戻る。 | [Realtime API](../../doc/realtime_api.md) |
| REQ-005 | YAMLによる初期設定とシリアルサーボに対応する。 | 対応機器でYAMLの設定が起動時に反映され、シリアルサーボが動作する。 | [README](../../README.md)、[基本的な利用方法](../../doc/basic_usage.md) |
| REQ-006 | ユーザーアプリケーションをModとして追加できる。 | 追加したModをビルドし、選択して動かせる。 | [README](../../README.md#ユーザアプリケーションの作成について) |
| REQ-007 | GPT-Liveの音声対話中に、委譲された依頼を`client`モードでxangiにテキストで送り、xangiの回答をGPT-Liveの音声で聞ける。 | 接続可能なxangiを用意し、GPT-Liveに委譲対象の依頼を発話する。その依頼がxangiに届き、対応するテキスト回答の内容がGPT-Liveの音声応答に反映される。 | ユーザー要望、[xangiのテキスト疎通確認](note/xangi-text-conversation.md) |
| REQ-008 | ユーザーがGPT-Liveの委譲方式を`responses`と`client`（xangi）の間で切り替えられる。 | ユーザーが各方式を選び、選択反映後の新しいGPT-Liveセッションで、`responses`選択時はResponses、`client`選択時はxangiが委譲された依頼を処理する。 | ユーザー要望 |

REQ-007を先行して確認する。REQ-008は後続段階で満たす。

## 未確定・未整理

- REQ-008の選択画面・操作方法、設定の保持方法、既定値は後続段階で決める。

- すべての機器・オプション・サービスの組み合わせをサポートするという要求ではない。
- Realtime APIの応答時間など、根拠資料に受入しきい値がない項目は数値を規定しない。
- Web設定、ヘッドタッチ、ESP-NOW等の詳細は既存設計に記録されている。対象機能の変更時に要求と受入条件を整理する。コードから観察しただけの挙動は承認済み要求としない。
