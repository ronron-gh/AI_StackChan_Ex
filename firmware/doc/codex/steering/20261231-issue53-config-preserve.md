# issue #53 Web設定ページで保存すると画面にない設定が失われる

## 目的・対象範囲
- Web設定ページ（`/config`）でSaveすると、画面に入力欄のない設定（TTS/STTのAPIキー、`llm.type`、`tts`/`stt`/`wakeword`/`audio`/`moduleLLM`、`llm.model`/`llm.customEndpoint`、Basicの`speed`/`bluetooth`/`balloon`等）が失われる問題を修正する。
- 投稿者の修正案どおり、保存時に既存YAMLを読み込み、画面から受け取った項目だけを置き換える。
- Web設定はRealtime API構成を想定していたが、Wi-Fi設定目的だけの利用でも既存設定を壊さないことを受入条件とする。

## 主な変更ファイル
- `src/WebAPI.cpp`
- `incbin/config.js`
- `doc/fw_design/fw_design.md`
- 本ステアリングファイル

## 実装方針
- `POST /config` は3つのYAMLについて、既存ファイルがあれば解析して土台とし、POSTされた項目だけを深くマージ（オブジェクトは再帰マージ、スカラー・配列は置換）してからYAMLへ戻す。
- 既存ファイルが解析できない場合は上書きせずエラーを返す（設定消失を防ぐ）。
- 既存ファイルが無い場合は従来どおり画面の項目で新規作成する。Secret設定は検証に必要なキー（`wifi.ssid/password`、`apikey.aiservice/tts/stt`）が無ければ空文字で補う。
- `config.js` は画面にない `apikey.tts` / `apikey.stt` を送信しない（既存値を保持する）。
- `llm.type` が画面の選択肢（0/3）以外の場合、現在の値を表す選択肢を追加して選択状態にし、保存で0に丸めない。
- サーボの `lower_limit` / `upper_limit` は未設定の場合、GETで既定値を補わず画面を空欄とし、空欄のまま保存した場合は送信せず既存状態（未設定）を保持する。

## 副作用・戻し方
- YAMLのコメントと書式は保存時に失われる（解析して再生成するため）。設定値自体は保持される。
- 戻す場合は本変更の差分を revert する。

## 確認方法
- [x] `git diff --check`
- [ ] PlatformIO ビルド（CI）
- [ ] 実機で、画面にない設定を含むYAMLを用意し、Wi-Fiだけ変更してSave→Restart後に設定が残ることを確認

## レビュー
- ユーザーが投稿者の修正案どおりの対応とプルリク作成を指示。PR上でレビューする前提で実装する。

## 確認結果
- 未記入（ビルド・実機確認の結果を追記する）
