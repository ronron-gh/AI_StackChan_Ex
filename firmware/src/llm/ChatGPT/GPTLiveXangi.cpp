#if defined(GPTLIVE_FULL_DUPLEX) && defined(GPTLIVE_XANGI)
#include "GPTLiveXangi.h"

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
bool readLine(WiFiClient& stream, String& line, uint32_t startedAt, uint32_t timeoutMs)
{
    line = "";
    bool oversized = false;
    while(millis() - startedAt < timeoutMs){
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

void runGPTLiveXangiProbe(const char* text)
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
        return;
    }
    const int eventStatus = events.GET();
    if(eventStatus != HTTP_CODE_OK){
        Serial.printf("[GPTLive xangi] SSE HTTP status: %d\n", eventStatus);
        return;
    }

    auto& stream = events.getStream();
    String line;
    const uint32_t readyAt = millis();
    while(readLine(stream, line, readyAt, READY_TIMEOUT_MS) && line != "event: ready"){}
    if(line != "event: ready"){
        Serial.println("[GPTLive xangi] SSE ready not received");
        return;
    }

    String turnId;
    {
        WiFiClient inboxSocket;
        HTTPClient inbox;
        inbox.setConnectTimeout(4000);
        inbox.setTimeout(4000);
        if(!inbox.begin(inboxSocket, baseUrl + "/api/device/inbox")){
            Serial.println("[GPTLive xangi] Invalid inbox URL");
            return;
        }
        JsonDocument request;
        request["text"] = text;
        request["source"] = "stackchan-test";
        String body;
        serializeJson(request, body);
        inbox.addHeader("Content-Type", "application/json");
        const int status = inbox.POST(body);
        if(status != HTTP_CODE_ACCEPTED){
            Serial.printf("[GPTLive xangi] Inbox HTTP status: %d\n", status);
            return;
        }
        const String reply = inbox.getString();
        JsonDocument receipt;
        if(reply.length() > MAX_LINE_BYTES || deserializeJson(receipt, reply) || !receipt["accepted"].as<bool>()){
            Serial.println("[GPTLive xangi] Invalid inbox receipt");
            return;
        }
        turnId = receipt["turn_id"].as<String>();
    }
    if(turnId.isEmpty()){
        Serial.println("[GPTLive xangi] Receipt missing turn_id");
        return;
    }
    Serial.printf("[GPTLive xangi] Accepted turn: %s\n", turnId.c_str());

    // The open SSE socket also holds events that arrived before the POST receipt.
    JsonDocument filter;
    filter["type"] = true;
    filter["turn_id"] = true;
    filter["text"] = true;
    JsonDocument event;
    const uint32_t acceptedAt = millis();
    while(readLine(stream, line, acceptedAt, RESPONSE_TIMEOUT_MS)){
        if(!line.startsWith("data:") ||
           deserializeJson(event, line.c_str() + 5, DeserializationOption::Filter(filter))) continue;
        if(turnId != (event["turn_id"] | "")) continue;
        const String type = event["type"].as<String>();
        if(type == "turn.complete"){
            const char* answer = event["text"] | "";
            if(*answer) Serial.printf("[GPTLive xangi] Answer: %s\n", answer);
            else Serial.println("[GPTLive xangi] Completion missing answer text");
            return;
        }
        if(type == "turn.aborted" || type == "agent.error"){
            Serial.printf("[GPTLive xangi] %s: %s\n", type.c_str(), turnId.c_str());
            return;
        }
    }
    Serial.println("[GPTLive xangi] SSE disconnected or response timed out");
}
#endif
