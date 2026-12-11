# GPT-Liveからxangiへの委譲

## 目的と範囲

CoreS3のGPT-Liveで、委譲した依頼をxangiに送り、回答を音声で聞けることを確認する。[REQ-007とREQ-008](../../requirement.md)および[設計案](../../fw_design/fw_design.md#xangiへのクライアント委譲)を参照。REQ-008のユーザー設定は後続の判断とする。

## 実装方針

- `platformio.ini` のCoreS3 Realtime構成で `GPTLIVE_XANGI` を任意指定できるようにする。フラグを外して再ビルドすれば既存のResponses構成に戻る。
- `src/llm/ChatGPT/GPTLive.cpp` とヘッダーでは、音声・ライフサイクル・WebSocket処理を共用して委譲方式ごとの差分をセッション開始とイベント処理に置く。
- `src/llm/ChatGPT` にxangiのHTTP/SSE処理を置く。音声処理と並行する作業タスクと有界の受け渡し領域が増えるため、待ち時間・メモリと切断時の終了を確認する。先行のxangi構成で使える委譲はテキスト応答。Responses用の組み込み関数・MCP連携の移植は今回の対象外。

## 先行検証の設計案

- 先行検証中はGPT-Liveのセッションを既存のResponses構成で開始する。`GPTLIVE_XANGI` を有効にした検証ビルドでワーカーを起動し、`GPTLive::onTransportConnected()` から固定文の送信を起動後の初回接続に限りキューへ登録する。タッチや `session.started` は不要。再接続で再送せず、再試験時は本体を再起動する。
- ワーカーはSSEの `ready` を確認してから `Please reply briefly with hello.` をxangiのデバイス入力APIに送る。検証先は `http://192.168.2.111:18888` をビルド時に指定する。HTTP応答の `turn_id` と一致する `turn.complete` の回答をシリアルに出す。成功例は `Hello!`。接続失敗・応答期限切れ・xangiのエラーもシリアルに記録する。
- WebSocket側ではキュー登録だけを行い、ネットワーク処理はFreeRTOSのワーカー内で行う。先行検証の固定文にはLiveの委譲IDがないため、結果はシリアルで確認する。
- REQ-007の実装では、同じワーカーへの入力を委譲に対応する文字起こしに替え、結果をWebSocketタスク経由でGPT-Liveへ返す。固定文の起動時送信は先行検証の完了後に取り除く。

## 作業と確認

- [x] 要求・設計案を記録し、既存のGPT-Liveの再利用範囲を整理する。
- [x] xangiワーカーの先行実装についてレビューを完了する。
- [x] xangiワーカーと固定文の送信を実装し、CoreS3向けにフラグ有無でビルドする。
- [x] CoreS3実機でxangiの回答を受信する（ユーザー確認）。
- [ ] CoreS3実機で再接続時に再送しないことを確認する。
- [ ] 入力文字起こしを委譲に対応付ける条件と、接続・応答の上限を実装前に確認する。
- [ ] フラグによる委譲方式の切り替え、回答の返却とセッション終了処理を実装し、固定文の送信を取り除く。
- [ ] `m5stack-cores3-realtime` のフラグ有無をビルドし、音声会話、委譲結果、既存関数、タイムアウト・切断・再接続を実機で確認する。

PCからxangiへのテキスト往復は[疎通確認手順](../../note/xangi-text-conversation.md)で確認済み。先行検証用ファームウェアの `m5stack-cores3-realtime` ビルドは `GPTLIVE_XANGI` 有効・無効の両方で成功。PCからはHTTP/1.0でSSEの `ready` を受信できることも確認した。ユーザーがCoreS3実機で先行検証の動作を確認した。再接続時の個別の確認結果は未記録。

### CoreS3での先行検証手順

1. `platformio.ini` の `m5stack-cores3-realtime` で `-DGPTLIVE_XANGI` と `-DGPTLIVE_XANGI_ENDPOINT=192.168.2.111:18888` のコメントを外す。接続先を変更する場合はホストとポートを指定する。
2. CoreS3を接続して `pio run -e m5stack-cores3-realtime -t upload` で書き込む。115200 bpsでシリアルモニターを開き、本体を再起動する。
3. `[GPTLive] WebSocket connected` に続いて `[GPTLive xangi] Accepted turn:` と `[GPTLive xangi] Answer: Hello!` が出れば成功。回答文は実行ごとに変わりうる。SSE購読の `ready` は5秒、受理後の応答は45秒を上限とする。
4. 本体を再起動せず一時的に接続を切り、WebSocket再接続後に xangi へ再送されないことを確認する。
