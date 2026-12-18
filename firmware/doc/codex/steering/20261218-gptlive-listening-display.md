# GPT-LiveのListening表示のちらつき改善

- 目的と範囲。CoreS3のGPT-Liveで応答音声の再生レベルがしきい値をまたぐと、吹き出しが空欄と `Listening...` の間で切り替わる。録音中は `Listening...` に統一する。
- 要求と設計。[REQ-004](../../requirement.md#要求と受入条件)と[GPTLive Full Duplex](../../fw_design/fw_design.md#gptlive-full-duplex)を参照。
- 実装と影響。`GPTLive::webSocketProcess()` の吹き出し更新から再生レベルによる分岐を外す。音声送受信、再生レベル判定、セッション状態の処理は既存の経路を使う。戻す場合は表示更新に再生レベルによる分岐を戻す。

- [x] 要求と設計の案を記録する。
- [x] 表示案のレビューを完了する。
- [x] 表示の条件を更新する。
- [x] `m5stack-cores3-realtime` をビルドする（`GPTLIVE_XANGI` 有効で成功）。
- [x] CoreS3実機で表示の変更を確認する（ユーザー確認）。

公開向けに `GPTLIVE_XANGI` と接続先の指定をコメントアウトし、既定の委譲方式をResponsesに戻した。
