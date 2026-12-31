# main から develop への自動同期

## 目的と範囲
- develop に複数の修正を保持しながら main の更新を取り込む。逆方向のマージは対象外。
- doc/requirement.md「目的と適用範囲」、doc/fw_design/fw_design.md 第1章を確認。リポジトリ運用のみのため該当するFW要求IDはなく、両文書は変更しない。
- 対象はリポジトリ直下の `.github/workflows/platformio-ci.yml` と本書。最新の main から専用ブランチを作り、Issue #50 のブランチとは分ける。

## 方針と副作用
- main への push で既存の Core2・CoreS3 ビルドが両方成功した後に同期する。初回確認用に main からの手動実行も可能にする。
- 同期ジョブだけに contents: write を付与。実行対象が main の最新でなければスキップする。取り込み済みなら何もしない。
- develop を起点に fast-forward 可能ならそのまま進め、分岐時は通常マージする。競合や push 拒否時は失敗を表示し、強制 push しない。
- GITHUB_TOKEN による push では既存の push CI が再実行されないため、分岐時は統合結果を権限を分けた読み取り専用ジョブで両環境ビルドし、検証したコミットだけを反映する。
- 戻す場合は同期処理の追加を revert する。既に同期した履歴は残す。

## 確認
- [x] リモートの差分と保護状態を確認。main が3コミット先行、develop 独自の変更なし。両方とも保護なし。
- [x] レビュー後に実装し、YAML と差分を確認する。
- [x] 一時リポジトリで追従・分岐・同期済み・競合・並行更新を検証する。
- [ ] main への導入後に Actions の結果と develop の履歴を確認する。

## 確認結果
- 承認後に `ci/sync-main-to-develop` で実装。差分チェックは正常。js-yaml でアンカーを展開し、4ジョブの構成、両機種のビルド設定、同期ジョブだけが書き込み可能なことを確認。
- 一時リポジトリでワークフローのシェル処理を実行。分岐時は同じ親と日時から生成したマージコミットの SHA が検証時と push 時で一致した。競合・並行更新・古い main の実行では develop を変更しなかった。
- 実際の GitHub Actions と両機種のビルドは未確認。導入後は main の PlatformIO CI で各ジョブを確認し、`git fetch origin` 後に `git merge-base --is-ancestor origin/main origin/develop` の終了コード 0 を確認する。並行更新で停止した場合は最新の main から手動実行する。
