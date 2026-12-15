#if defined(GPTLIVE_FULL_DUPLEX) && defined(GPTLIVE_XANGI)
#include "GPTLiveXangi.h"
#include "GPTLive.h"

#include <algorithm>
#include <ArduinoJson.h>
#include <HTTPClient.h>

#ifndef GPTLIVE_XANGI_ENDPOINT
#error "Set GPTLIVE_XANGI_ENDPOINT to the xangi host and port"
#endif
#define XANGI_STRING_LITERAL_IMPL(value) #value
#define XANGI_STRING_LITERAL(value) XANGI_STRING_LITERAL_IMPL(value)

namespace {
constexpr char BASE_URL[] = "http://" XANGI_STRING_LITERAL(GPTLIVE_XANGI_ENDPOINT);
constexpr uint32_t READY_TIMEOUT_MS = 5000;
constexpr uint32_t RESPONSE_TIMEOUT_MS = 45000;
constexpr size_t MAX_LINE_BYTES = 8192;

// Read one SSE line while keeping the deadline independent of socket activity.
bool readLine(WiFiClient& stream, String& line, uint32_t startedAt, uint32_t timeoutMs, const std::atomic<uint32_t>& generation, uint32_t expectedGeneration)
{
    line = "";
    bool oversized = false;
    while(millis() - startedAt < timeoutMs && generation.load() == expectedGeneration){
        const int byte = stream.read();
        if(byte < 0){
            if(!stream.connected()) return false;
            vTaskDelay(1);
        }else if(byte == '\n'){
            if(!oversized){
                if(line.endsWith("\r")) line.remove(line.length() - 1);
                return true;
            }
            line = "";
            oversized = false;
        }else if(!oversized){
            oversized = line.length() >= MAX_LINE_BYTES || !line.concat(static_cast<char>(byte));
        }
    }
    return false;
}
}

String requestGPTLiveXangi(const char* text, const std::atomic<uint32_t>& generation,
                          uint32_t expectedGeneration)
{
    const String baseUrl = BASE_URL;
    WiFiClient eventSocket;
    HTTPClient events;
    events.setConnectTimeout(4000);
    events.setTimeout(4000);
    // HTTP/1.0 avoids chunk framing in the raw stream returned by HTTPClient.
    events.useHTTP10(true);
    if(!events.begin(eventSocket, baseUrl + "/api/events/stream")){
        Serial.println("[GPTLive xangi] Invalid SSE URL");
        return {};
    }
    const int eventStatus = events.GET();
    if(eventStatus != HTTP_CODE_OK){
        Serial.printf("[GPTLive xangi] SSE HTTP status: %d\n", eventStatus);
        return {};
    }

    auto& stream = events.getStream();
    String line;
    const uint32_t readyAt = millis();
    while(readLine(stream, line, readyAt, READY_TIMEOUT_MS, generation, expectedGeneration) && line != "event: ready"){}
    if(line != "event: ready"){
        Serial.println("[GPTLive xangi] SSE ready not received");
        return {};
    }

    if(generation.load() != expectedGeneration) return {};
    String turnId;
    {
        WiFiClient inboxSocket;
        HTTPClient inbox;
        inbox.setConnectTimeout(4000);
        inbox.setTimeout(4000);
        if(!inbox.begin(inboxSocket, baseUrl + "/api/device/inbox")){
            Serial.println("[GPTLive xangi] Invalid inbox URL");
            return {};
        }
        JsonDocument request;
        request["text"] = text;
        request["source"] = "stackchan-gptlive";
        String body;
        serializeJson(request, body);
        inbox.addHeader("Content-Type", "application/json");
        if(generation.load() != expectedGeneration) return {};
        const int status = inbox.POST(body);
        if(status != HTTP_CODE_ACCEPTED){
            Serial.printf("[GPTLive xangi] Inbox HTTP status: %d\n", status);
            return {};
        }
        const String reply = inbox.getString();
        JsonDocument receipt;
        if(reply.length() > MAX_LINE_BYTES || deserializeJson(receipt, reply) || !receipt["accepted"].as<bool>()){
            Serial.println("[GPTLive xangi] Invalid inbox receipt");
            return {};
        }
        turnId = receipt["turn_id"].as<String>();
    }
    if(turnId.isEmpty()){
        Serial.println("[GPTLive xangi] Receipt missing turn_id");
        return {};
    }
    Serial.printf("[GPTLive xangi] Accepted turn: %s\n", turnId.c_str());

    // The open SSE socket also holds events that arrived before the POST receipt.
    JsonDocument filter;
    filter["type"] = true;
    filter["turn_id"] = true;
    filter["text"] = true;
    JsonDocument event;
    const uint32_t acceptedAt = millis();
    while(readLine(stream, line, acceptedAt, RESPONSE_TIMEOUT_MS, generation, expectedGeneration)){
        if(!line.startsWith("data:") ||
           deserializeJson(event, line.c_str() + 5, DeserializationOption::Filter(filter))) continue;
        if(turnId != (event["turn_id"] | "")) continue;
        const String type = event["type"].as<String>();
        if(type == "turn.complete"){
            const char* answer = event["text"] | "";
            return String(answer);
        }
        if(type == "turn.aborted" || type == "agent.error"){
            Serial.printf("[GPTLive xangi] %s: %s\n", type.c_str(), turnId.c_str());
            return {};
        }
    }
    if(generation.load() == expectedGeneration)
        Serial.println("[GPTLive xangi] SSE disconnected or response timed out");
    return {};
}

bool GPTLive::initXangi()
{
    xangiRequests = xQueueCreate(1, sizeof(XangiJob));
    xangiResults = xQueueCreate(1, sizeof(XangiJob));
    if(xangiRequests && xangiResults &&
       xTaskCreate(xangiWorker, "gptLiveXangi", 8192, this, 1, nullptr) == pdPASS) return true;
    if(xangiRequests) vQueueDelete(xangiRequests);
    if(xangiResults) vQueueDelete(xangiResults);
    xangiRequests = xangiResults = nullptr;
    return false;
}

void GPTLive::xangiWorker(void* context)
{
    auto& live = *static_cast<GPTLive*>(context);
    XangiJob job{};
    for(;;){
        if(xQueueReceive(live.xangiRequests, &job, portMAX_DELAY) != pdTRUE ||
           job.generation != live.xangiGeneration.load()) continue;
        const String answer = requestGPTLiveXangi(job.text, live.xangiGeneration, job.generation);
        if(job.generation != live.xangiGeneration.load()) continue;
        // A byte cap is conservative for the API's 500-token limit.
        size_t bytes = std::min<size_t>(answer.length(), 480);
        while(bytes && (static_cast<uint8_t>(answer.c_str()[bytes]) & 0xc0) == 0x80) --bytes;
        if(bytes) memcpy(job.text, answer.c_str(), bytes);
        job.text[bytes] = '\0';
        xQueueOverwrite(live.xangiResults, &job);
    }
}

void GPTLive::resetXangi()
{
    xangiGeneration.fetch_add(1);
    if(xangiRequests) xQueueReset(xangiRequests);
    if(xangiResults) xQueueReset(xangiResults);
    xangiTranscript.clear();
    xangiSeen.clear();
    xangiPendingId = "";
    xangiOffset = xangiRequestedAt = xangiTranscriptAt = xangiConsumedUntil = 0;
    xangiDroppedUntil = xangiOutputEnd = 0;
    xangiBusy = false;
}

void GPTLive::handleXangiEvent(const String& type)
{
    if(sessionState.load() != SessionState::Active || !recordingRequested.load() || sessionFailed) return;
    if(type == "session.output_transcript.delta"){
        const uint32_t end = msgDoc["end_ms"] | uint32_t{0};
        xangiOutputEnd = std::max(xangiOutputEnd, end);
        return;
    }
    if(type == "session.input_transcript.delta"){
        if(!msgDoc["start_ms"].is<uint32_t>() || !msgDoc["end_ms"].is<uint32_t>()) return;
        const uint32_t start = msgDoc["start_ms"];
        const uint32_t end = msgDoc["end_ms"];
        const char* text = msgDoc["delta"] | "";
        if(end <= start || end <= xangiConsumedUntil || !*text) return;
        if(strlen(text) >= sizeof(XangiJob::text)){
            xangiDroppedUntil = std::max(xangiDroppedUntil, end);
            return;
        }
        if(xangiTranscript.size() == 32){
            xangiDroppedUntil = std::max(xangiDroppedUntil, xangiTranscript.front().end);
            xangiTranscript.erase(xangiTranscript.begin());
        }
        xangiTranscript.push_back({start, end, text});
        xangiTranscriptAt = millis();
        return;
    }
    if(type != "session.delegation.created" || msgDoc["delegation"]["target"] != "client") return;
    const String id = msgDoc["delegation"]["id"] | "";
    if(id.isEmpty() || id.length() >= sizeof(XangiJob::id) ||
       std::find(xangiSeen.begin(), xangiSeen.end(), id) != xangiSeen.end()) return;
    if(xangiSeen.size() == 128){
        Serial.println("[GPTLive xangi] Delegation limit reached");
        return;
    }
    xangiSeen.push_back(id);
    if(xangiBusy || !xangiPendingId.isEmpty()){
        sendXangiResult(id.c_str(), "xangi is already handling a request.");
        return;
    }
    if(!msgDoc["offset_ms"].is<uint32_t>()){
        sendXangiResult(id.c_str(), "The request could not be identified. Please repeat it.");
        return;
    }
    xangiPendingId = id;
    xangiOffset = msgDoc["offset_ms"].as<uint32_t>();
    xangiRequestedAt = millis();
}

void GPTLive::processXangi()
{
    if(!xangiResults || sessionState.load() != SessionState::Active || sessionFailed) return;
    XangiJob job{};
    if(xQueueReceive(xangiResults, &job, 0) == pdTRUE && job.generation == xangiGeneration.load()){
        xangiBusy = false;
        sendXangiResult(job.id, job.text[0] ? job.text : "xangi did not return an answer.");
    }
    if(xangiPendingId.isEmpty()) return;

    // 端末の受信時間軸。委譲と最後の入力断片のうち、後に届いた方から300 ms待つ。
    // 断片が追加で届いても、待機の上限は委譲受信から2秒。
    const uint32_t now = millis();
    const uint32_t elapsed = now - xangiRequestedAt;
    const bool settled = elapsed >= 300 && now - xangiTranscriptAt >= 300;
    if(elapsed < 2000 && !settled) return;

    // 受信順が前後しても、発話の開始順に断片をつなぐ。
    std::stable_sort(xangiTranscript.begin(), xangiTranscript.end(),
        [](const XangiTranscript& a, const XangiTranscript& b){ return a.start < b.start; });
    String text;
    // Liveセッションの時間軸。委譲時刻 (offset_ms) の直前15秒を候補とし、
    // 前回までに使った入力や委譲前に終わった応答を境に、対象範囲を絞る。
    uint32_t lowerBound = std::max(xangiConsumedUntil, xangiOffset > 15000 ? xangiOffset - 15000 : 0);
    if(xangiOutputEnd <= xangiOffset) lowerBound = std::max(lowerBound, xangiOutputEnd);
    uint32_t consumed = lowerBound;
    // 対象範囲に保持できなかった断片があれば、不完全な依頼を送らない。
    bool complete = settled && xangiDroppedUntil <= lowerBound;
    for(const auto& entry : xangiTranscript){
        if(entry.end <= lowerBound || entry.start > xangiOffset) continue;
        consumed = std::max(consumed, entry.end);
        if(text.length() + entry.text.length() >= sizeof(job.text) || !text.concat(entry.text)){
            complete = false;
            break;
        }
    }
    text.trim();
    // 対象の断片がまだなければ、遅れて届く可能性があるため上限まで待つ。
    if(elapsed < 2000 && text.isEmpty() && complete) return;

    job.generation = xangiGeneration.load();
    xangiPendingId.toCharArray(job.id, sizeof(job.id));
    xangiPendingId = "";
    if(!complete || text.isEmpty()){
        sendXangiResult(job.id, "The request could not be identified. Please repeat it.");
        return;
    }
    text.toCharArray(job.text, sizeof(job.text));
    if(xQueueSend(xangiRequests, &job, 0) != pdTRUE){
        sendXangiResult(job.id, "xangi is already handling a request.");
        return;
    }
    xangiConsumedUntil = consumed;
    xangiBusy = true;
    Serial.printf("[GPTLive xangi] Delegated %s (%u bytes)\n", job.id, text.length());
}

void GPTLive::sendXangiResult(const char* id, const char* text)
{
    JsonDocument doc;
    doc["type"] = "session.commentary.append";
    doc["delegation_id"] = id;
    doc["content"] = text;
    String payload;
    serializeJson(doc, payload);
    if(!webSocket.sendTXT(payload)) Serial.println("[GPTLive xangi] Could not send commentary");
}
#endif
