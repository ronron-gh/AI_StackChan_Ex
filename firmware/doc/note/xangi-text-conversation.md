# LAN 上の xangi とテキストで会話する

Windows PC の PowerShell から xangi にメッセージを送り、テキストの応答を確認する。検証時の接続先は `192.168.2.111:18888`。PC から xangi に直接接続するため、スタックチャンの実機や GPT-Live は不要。

## 1. 接続を確認する

PowerShell を開き、次を実行する。別の環境では IP アドレスとポートを置き換える。

```powershell
$base = 'http://192.168.2.111:18888'
curl.exe --noproxy '*' --max-time 5 -i "$base/health"
```

`HTTP/1.1 200 OK` と `{"status":"ok","port":18888}` が返れば接続できている。接続できない場合は、xangi の起動状態、LAN からアクセスできる待ち受け設定、接続先のファイアウォールを確認する。

## 2. 応答イベントを購読する

同じ PowerShell で次を実行する。`event: ready` が表示されたら、このウィンドウを開いたままにする。送信前に購読を開始すると、短時間で返った応答も受け取れる。

```powershell
curl.exe --noproxy '*' -N "$base/api/events/stream"
```

## 3. テストメッセージを送る

別の PowerShell を開いて実行する。

```powershell
$base = 'http://192.168.2.111:18888'
$body = @{
    text = 'Please reply briefly with hello.'
    source = 'stackchan-test'
} | ConvertTo-Json -Compress

$result = Invoke-RestMethod -Method Post -Uri "$base/api/device/inbox" `
    -ContentType 'application/json' -Body $body -TimeoutSec 10
$result | Select-Object accepted, turn_id
```

`accepted` が `True` なら依頼を受理している。`turn_id` を控える。デバイス入力に認証トークンを設定している環境では、送信時に `-Headers @{ Authorization = "Bearer $deviceToken" }` を追加する。`$deviceToken` には xangi 側で設定したトークンを入れる。

## 4. 応答を確認する

購読側のウィンドウで、送信結果と同じ `turn_id` を持つ `turn.complete` の `text` を確認する。受理された時点では処理中の場合がある。`agent.error` や `turn.aborted` が出た場合は、そのイベントを確認する。確認後、購読側で Ctrl+C を押して終了する。

2026-12-11 の確認では、次の応答が返った。応答文は xangi のバックエンドや設定によって変わる。

```json
{"type":"turn.complete","turn_id":"web-msg-device-1796973049821","text":"Hello!"}
```

[xangi の外部イベントとデバイス入力 API](https://github.com/karaage0703/xangi/blob/main/docs/en/events.md)
