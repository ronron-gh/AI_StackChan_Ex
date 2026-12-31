#include <ESP32WebServer.h>
#include <nvs.h>
#include <SD.h>
#include <SPIFFS.h>
#include "WebAPI.h"
#include "Avatar.h"
#include "StackchanExConfig.h"
#include "llm/ChatGPT/ChatGPT.h"
#include "llm/ChatGPT/FunctionCall.h"
#include "Robot.h"

using namespace m5avatar;
extern Avatar avatar;
extern uint8_t m5spk_virtual_channel;
extern String STT_API_KEY;
extern StackchanExConfig system_config;

ESP32WebServer server(80);

// C++11 multiline string constants are neato...
static const char HEAD[] PROGMEM = R"KEWL(
<!DOCTYPE html>
<html lang="ja">
<head>
  <meta charset="UTF-8">
  <title>AIｽﾀｯｸﾁｬﾝ</title>
</head>)KEWL";


#define IMPORT_FILE(section, filename, symbol) \
static constexpr const char* filename_##symbol = filename; \
extern const uint8_t symbol[], sizeof_##symbol[]; \
asm(\
  ".section " #section "\n"\
  ".balign 4\n"\
  ".global " #symbol "\n"\
  #symbol ":\n"\
  ".incbin \"incbin/" filename "\"\n"\
  ".global sizeof_" #symbol "\n"\
  ".set sizeof_" #symbol ", . - " #symbol "\n"\
  ".balign 4\n"\
  ".section \".text\"\n")

IMPORT_FILE(.rodata, "home.html", home_html);
IMPORT_FILE(.rodata, "config.html", config_html);
IMPORT_FILE(.rodata, "config.js", config_js);
IMPORT_FILE(.rodata, "personalize.html", personalize_html);
IMPORT_FILE(.rodata, "personalize.js", personalize_js);

static const char* SPIFFS_SEC_CONFIG_PATH = "/SC_SecConfig.yaml";
static const char* SPIFFS_BASIC_CONFIG_PATH = "/SC_BasicConfig.yaml";
static const char* SPIFFS_EX_CONFIG_PATH = "/SC_ExConfig.yaml";

String read_text_file(fs::FS& fs, const char* path)
{
  File file = fs.open(path, FILE_READ);
  if(!file){
    return "";
  }
  String data = file.readString();
  file.close();
  return data;
}

bool write_text_file_atomic(fs::FS& fs, const char* path, const String& data, String* error)
{
  String temp_path = String(path) + ".tmp";
  File temp = fs.open(temp_path.c_str(), FILE_WRITE);
  if(!temp){
    if(error != nullptr){
      *error = String("Cannot open temp file: ") + temp_path;
    }
    return false;
  }
  size_t written = temp.print(data);
  temp.flush();
  temp.close();
  if(written != data.length()){
    fs.remove(temp_path.c_str());
    if(error != nullptr){
      *error = String("Failed to write full data: ") + path;
    }
    return false;
  }
  if(fs.exists(path)){
    fs.remove(path);
  }
  if(!fs.rename(temp_path.c_str(), path)){
    fs.remove(temp_path.c_str());
    if(error != nullptr){
      *error = String("Failed to rename temp file: ") + path;
    }
    return false;
  }
  return true;
}

bool parse_yaml_file(fs::FS& fs, const char* path, DynamicJsonDocument& doc)
{
  String yaml = read_text_file(fs, path);
  if(yaml.length() == 0){
    return false;
  }
  return !deserializeYml(doc, yaml.c_str());
}

bool validate_mcp_servers(JsonObjectConst llm, String* error)
{
  JsonVariantConst value = llm["mcpServers"];
  if(value.isNull()){
    return true;
  }
  if(!value.is<JsonArrayConst>()){
    *error = "llm.mcpServers must be an array";
    return false;
  }
  JsonArrayConst servers = value.as<JsonArrayConst>();
  if(servers.size() > LLM_N_MCP_SERVERS_MAX){
    *error = "llm.mcpServers must contain at most " + String(LLM_N_MCP_SERVERS_MAX) + " servers";
    return false;
  }
  int index = 0;
  for(JsonVariantConst item : servers){
    if(!item.is<JsonObjectConst>()){
      *error = "llm.mcpServers[" + String(index) + "] must be an object";
      return false;
    }
    JsonObjectConst server = item.as<JsonObjectConst>();
    if(!server["name"].is<const char*>() || server["name"].as<String>().length() == 0){
      *error = "llm.mcpServers[" + String(index) + "].name is required";
      return false;
    }
    if(!server["disabled"].is<bool>()){
      *error = "llm.mcpServers[" + String(index) + "].disabled must be true or false";
      return false;
    }
    if(!server["url"].is<const char*>() || server["url"].as<String>().length() == 0){
      *error = "llm.mcpServers[" + String(index) + "].url is required";
      return false;
    }
    if(!server["port"].is<int>()){
      *error = "llm.mcpServers[" + String(index) + "].port must be an integer";
      return false;
    }
    int port = server["port"].as<int>();
    if(port < 1 || port > 65535){
      *error = "llm.mcpServers[" + String(index) + "].port must be from 1 to 65535";
      return false;
    }
    index++;
  }
  return true;
}

// 既存設定へ画面から受け取った項目だけを反映する。
// オブジェクトは再帰的にマージし、スカラーと配列は置き換える。
// 画面にない設定（TTS/STTのAPIキー、llm.model、speed等）を消さないための処理。
void merge_config_json(JsonVariant dst, JsonVariantConst src)
{
  if(dst.is<JsonObject>() && src.is<JsonObjectConst>()){
    JsonObject dst_obj = dst.as<JsonObject>();
    for(JsonPairConst kv : src.as<JsonObjectConst>()){
      merge_config_json(dst_obj[kv.key()], kv.value());
    }
  }else{
    dst.set(src);
  }
}

// 既存YAMLを土台に submitted の項目だけを置き換えたYAMLを返す。
// 既存ファイルが無い場合は submitted のみで新規作成する。
// 既存ファイルが解析できない場合は、設定を失わないよう失敗として上書きしない。
bool build_merged_yaml(const char* path, JsonObjectConst submitted, String& yaml, String* error)
{
  if(submitted.isNull()){
    if(error != nullptr){
      *error = String("Missing config object for ") + path;
    }
    return false;
  }
  DynamicJsonDocument doc(8192);
  String existing = read_text_file(SPIFFS, path);
  if(existing.length() > 0){
    DeserializationError err = deserializeYml(doc, existing.c_str());
    if(err || !doc.is<JsonObject>()){
      if(error != nullptr){
        *error = String("Cannot parse existing ") + path + ": " + err.c_str();
      }
      return false;
    }
  }else{
    doc.to<JsonObject>();
  }
  merge_config_json(doc.as<JsonVariant>(), submitted);
  if(doc.overflowed()){
    if(error != nullptr){
      *error = String("Config too large: ") + path;
    }
    return false;
  }
  yaml = "";
  if(serializeYml(doc.as<JsonVariant>(), yaml) == 0 || yaml.length() == 0){
    if(error != nullptr){
      *error = String("Cannot serialize ") + path;
    }
    return false;
  }
  return true;
}

bool build_secret_yaml(JsonObjectConst sec, String& yaml, String* error)
{
  if(!build_merged_yaml(SPIFFS_SEC_CONFIG_PATH, sec, yaml, error)){
    return false;
  }
  // 新規作成時など、検証に必要なキーが無い場合は空文字で補う。
  // 既存の apikey.tts / apikey.stt はマージで保持される。
  DynamicJsonDocument doc(2048);
  if(deserializeYml(doc, yaml.c_str())){
    if(error != nullptr){
      *error = "Cannot parse merged SC_SecConfig.yaml";
    }
    return false;
  }
  bool changed = false;
  const char* wifi_keys[] = {"ssid", "password"};
  for(const char* key : wifi_keys){
    if(!doc["wifi"][key].is<const char*>()){
      doc["wifi"][key] = "";
      changed = true;
    }
  }
  const char* apikey_keys[] = {"aiservice", "tts", "stt"};
  for(const char* key : apikey_keys){
    if(!doc["apikey"][key].is<const char*>()){
      doc["apikey"][key] = "";
      changed = true;
    }
  }
  if(changed){
    yaml = "";
    if(serializeYml(doc.as<JsonVariant>(), yaml) == 0 || yaml.length() == 0){
      if(error != nullptr){
        *error = "Cannot serialize SC_SecConfig.yaml";
      }
      return false;
    }
  }
  return true;
}

void handleRoot() {
  //Serial.println("handleRoot");
  //server.send(200, "text/plain", "hello from m5stack!");
  server.send_P(200, "text/html", (const char*)home_html, (size_t)sizeof_home_html);
}

void handle_config_html() {
  server.send_P(200, "text/html", (const char*)config_html, (size_t)sizeof_config_html);
}

void handle_config_js() {
  server.send_P(200, "application/javascript", (const char*)config_js, (size_t)sizeof_config_js);
}

void handle_personalize_html() {
  server.send_P(200, "text/html", (const char*)personalize_html, (size_t)sizeof_personalize_html);
}

void handle_personalize_js() {
  server.send_P(200, "application/javascript", (const char*)personalize_js, (size_t)sizeof_personalize_js);
}

void handleNotFound(){
  String message = "File Not Found\n\n";
  message += "URI: ";
  message += server.uri();
  message += "\nMethod: ";
  message += (server.method() == HTTP_GET)?"GET":"POST";
  message += "\nArguments: ";
  message += server.args();
  message += "\n";
  for (uint8_t i=0; i<server.args(); i++){
    message += " " + server.argName(i) + ": " + server.arg(i) + "\n";
  }
//  server.send(404, "text/plain", message);
  server.send(404, "text/html", String(HEAD) + String("<body>") + message + String("</body>"));
}

void handle_speech() {
#if defined(REALTIME_API) && !defined(REALTIME_API_WITH_TTS)
  // Realtime API構成では別TTSを初期化しないため、GPT-Live全二重時と同様に503を返す
  server.send(503, "text/plain", "Speech API is unavailable in the Realtime API configuration without TTS");
  return;
#endif
  if(robot == nullptr){
    server.send(503, "text/plain", String("Robot is not ready"));
    return;
  }
  String message = server.arg("say");
  String speaker = server.arg("voice");
  //if(speaker != "") {
  //  TTS_PARMS = TTS_SPEAKER + speaker;
  //}
  Serial.println(message);
  ////////////////////////////////////////
  // 音声の発声
  ////////////////////////////////////////
  //avatar.setExpression(Expression::Happy);
  robot->speech(message);
  server.send(200, "text/plain", String("OK"));
}

void handle_chat() {
  if(robot == nullptr){
    server.send(503, "text/plain", String("Robot is not ready"));
    return;
  }
  static String response = "";
  // tts_parms_no = 1;
  String text = server.arg("text");
  String speaker = server.arg("voice");
  //if(speaker != "") {
  //  TTS_PARMS = TTS_SPEAKER + speaker;
  //}

  robot->chat(text);

  server.send(200, "text/html", String(HEAD)+String("<body>")+response+String("</body>"));
}

void handle_role_set() {
  if(robot == nullptr || robot->llm == nullptr){
    server.send(503, "text/plain", String("LLM is not ready"));
    return;
  }
  String html = "";

  // POST以外は拒否
  if (server.method() != HTTP_POST) {
    return;
  }
  String role = server.arg("plain");

  // JSONデータをSPIFFSに保存
  if(robot->llm->save_userRole(role)){
    server.send(200, "text/plain", String("Role set successful"));
  }
  else{
    //html = "Failed to save role to SPIFFS.";
    server.send(500, "text/plain", String("Role set failed"));
  }
};

void handle_role_get() {
  if(robot == nullptr || robot->llm == nullptr){
    server.send(503, "text/plain", String("LLM is not ready"));
    return;
  }

  Serial.println("http request: handle_role_get");
  Serial.println(robot->llm->get_userRole());
  server.send(200, "text/plain", robot->llm->get_userRole());
};

void handle_memory_get() {
  if(robot == nullptr || robot->llm == nullptr){
    server.send(503, "text/plain", String("LLM is not ready"));
    return;
  }
  Serial.println("http request: handle_memory_get");
  Serial.println(robot->llm->get_userInfo());
  server.send(200, "text/plain", robot->llm->get_userInfo());
};

void handle_memory_clear() {
  if(robot == nullptr || robot->llm == nullptr){
    server.send(503, "text/plain", String("LLM is not ready"));
    return;
  }
  Serial.println("http request: handle_memory_clear");
  bool result = robot->llm->clear_userInfo();
  if(result){
    server.send(200, "text/plain", String("Memory clear successful"));
  }else{
    server.send(500, "text/plain", String("Memory clear failed"));
  }
};

void handle_face() {
  String expression = server.arg("expression");
  expression = expression + "\n";
  Serial.println(expression);
  switch (expression.toInt())
  {
    case 0: avatar.setExpression(Expression::Neutral); break;
    case 1: avatar.setExpression(Expression::Happy); break;
    case 2: avatar.setExpression(Expression::Sleepy); break;
    case 3: avatar.setExpression(Expression::Doubt); break;
    case 4: avatar.setExpression(Expression::Sad); break;
    case 5: avatar.setExpression(Expression::Angry); break;  
  } 
  server.send(200, "text/plain", String("OK"));
}

void handle_config_get() {
  DynamicJsonDocument response(8192);
  bool has_sec = SPIFFS.exists(SPIFFS_SEC_CONFIG_PATH);
  bool has_basic = SPIFFS.exists(SPIFFS_BASIC_CONFIG_PATH);
  bool has_ex = SPIFFS.exists(SPIFFS_EX_CONFIG_PATH);
  response["source"] = (has_sec || has_basic || has_ex) ? "spiffs" : "none";
  response["complete"] = has_sec && has_basic && has_ex;
#ifdef GPTLIVE_FULL_DUPLEX
  response["ui"]["openaiServiceLabel"] = "OpenAI GPT-Live";
#else
  response["ui"]["openaiServiceLabel"] = "OpenAI Realtime";
#endif

  JsonObject sec = response["sec"].to<JsonObject>();
  JsonObject wifi = sec["wifi"].to<JsonObject>();
  JsonObject apikey = sec["apikey"].to<JsonObject>();
  wifi["ssid"] = "";
  wifi["password"] = "";
  apikey["aiservice"] = "";
  apikey["tts"] = "";
  apikey["stt"] = "";
  DynamicJsonDocument sec_doc(2048);
  if(parse_yaml_file(SPIFFS, SPIFFS_SEC_CONFIG_PATH, sec_doc)){
    wifi["ssid"] = sec_doc["wifi"]["ssid"].as<String>();
    wifi["password"] = sec_doc["wifi"]["password"].as<String>();
    apikey["aiservice"] = sec_doc["apikey"]["aiservice"].as<String>();
    apikey["tts"] = sec_doc["apikey"]["tts"].as<String>();
    apikey["stt"] = sec_doc["apikey"]["stt"].as<String>();
  }else{
    secret_config_s* secret = system_config.getSecretSetting();
    if(secret != nullptr){
      wifi["ssid"] = secret->wifi_info.ssid;
      wifi["password"] = secret->wifi_info.password;
      apikey["aiservice"] = secret->api_key.ai_service;
      apikey["tts"] = secret->api_key.tts;
      apikey["stt"] = secret->api_key.stt;
    }
  }

  JsonObject basic = response["basic"].to<JsonObject>();
  JsonObject servo = basic["servo"].to<JsonObject>();
  servo["pin"]["x"] = 33;
  servo["pin"]["y"] = 32;
  servo["offset"]["x"] = 0;
  servo["offset"]["y"] = 0;
  servo["center"]["x"] = 90;
  servo["center"]["y"] = 90;
  // lower_limit / upper_limit は未設定なら返さない。
  // 既定値を返すと、保存時に可動範囲が書き換わってしまうため。
  basic["takao_base"] = false;
  basic["servo_type"] = "PWM";
  DynamicJsonDocument basic_doc(2048);
  if(parse_yaml_file(SPIFFS, SPIFFS_BASIC_CONFIG_PATH, basic_doc)){
    servo["pin"]["x"] = basic_doc["servo"]["pin"]["x"] | 33;
    servo["pin"]["y"] = basic_doc["servo"]["pin"]["y"] | 32;
    servo["offset"]["x"] = basic_doc["servo"]["offset"]["x"] | 0;
    servo["offset"]["y"] = basic_doc["servo"]["offset"]["y"] | 0;
    servo["center"]["x"] = basic_doc["servo"]["center"]["x"] | 90;
    servo["center"]["y"] = basic_doc["servo"]["center"]["y"] | 90;
    if(basic_doc["servo"]["lower_limit"]["x"].is<int>()){
      servo["lower_limit"]["x"] = basic_doc["servo"]["lower_limit"]["x"].as<int>();
    }
    if(basic_doc["servo"]["lower_limit"]["y"].is<int>()){
      servo["lower_limit"]["y"] = basic_doc["servo"]["lower_limit"]["y"].as<int>();
    }
    if(basic_doc["servo"]["upper_limit"]["x"].is<int>()){
      servo["upper_limit"]["x"] = basic_doc["servo"]["upper_limit"]["x"].as<int>();
    }
    if(basic_doc["servo"]["upper_limit"]["y"].is<int>()){
      servo["upper_limit"]["y"] = basic_doc["servo"]["upper_limit"]["y"].as<int>();
    }
    basic["takao_base"] = basic_doc["takao_base"] | false;
    basic["servo_type"] = basic_doc["servo_type"].as<String>().length() > 0
                         ? basic_doc["servo_type"].as<String>()
                         : String("PWM");
  }

  JsonObject ex = response["ex"].to<JsonObject>();
  JsonObject llm = ex["llm"].to<JsonObject>();
  llm["type"] = LLM_TYPE_CHATGPT;
  llm["enableMemory"] = false;
  JsonArray mcp_servers = llm["mcpServers"].to<JsonArray>();
  DynamicJsonDocument ex_doc(4096);
  if(parse_yaml_file(SPIFFS, SPIFFS_EX_CONFIG_PATH, ex_doc)){
    llm["type"] = ex_doc["llm"]["type"] | LLM_TYPE_CHATGPT;
    llm["enableMemory"] = ex_doc["llm"]["enableMemory"] | false;
    JsonArrayConst stored_servers = ex_doc["llm"]["mcpServers"].as<JsonArrayConst>();
    int count = 0;
    for(JsonObjectConst stored_server : stored_servers){
      if(count >= LLM_N_MCP_SERVERS_MAX){
        break;
      }
      JsonObject server = mcp_servers.createNestedObject();
      server["name"] = stored_server["name"].as<String>();
      server["disabled"] = stored_server["disabled"] | false;
      server["url"] = stored_server["url"].as<String>();
      server["port"] = stored_server["port"] | 0;
      count++;
    }
  }else{
    ex_config_s ex_config = system_config.getExConfig();
    // 画面の選択肢（0/3）以外の llm.type もそのまま返し、保存で丸めない
    llm["type"] = ex_config.llm.type;
    llm["enableMemory"] = ex_config.llm.enableMemory;
    for(int i = 0; i < ex_config.llm.nMcpServers && i < LLM_N_MCP_SERVERS_MAX; i++){
      JsonObject server = mcp_servers.createNestedObject();
      server["name"] = ex_config.llm.mcpServer[i].name;
      server["disabled"] = ex_config.llm.mcpServer[i].disabled;
      server["url"] = ex_config.llm.mcpServer[i].url;
      server["port"] = ex_config.llm.mcpServer[i].port;
    }
  }

  String json;
  serializeJson(response, json);
  server.send(200, "application/json", json);
}

void handle_config_post() {
  if(server.method() != HTTP_POST){
    server.send(405, "text/plain", String("Method Not Allowed"));
    return;
  }

  String body = server.arg("plain");
  String error = "";
  DynamicJsonDocument request(8192);
  DeserializationError parse_error = deserializeJson(request, body);
  if(parse_error){
    server.send(400, "text/plain", String("JSON parse error: ") + parse_error.c_str());
    return;
  }
  if(!validate_mcp_servers(request["ex"]["llm"], &error)){
    server.send(400, "text/plain", error);
    return;
  }

  // 既存YAMLを土台に、画面から受け取った項目だけを置き換える。
  // 3ファイル分を先に生成し、失敗したらどれも書き込まない。
  String sec_yaml;
  String basic_yaml;
  String ex_yaml;
  if(!build_secret_yaml(request["sec"], sec_yaml, &error)
     || !build_merged_yaml(SPIFFS_BASIC_CONFIG_PATH, request["basic"], basic_yaml, &error)
     || !build_merged_yaml(SPIFFS_EX_CONFIG_PATH, request["ex"], ex_yaml, &error)){
    server.send(500, "text/plain", error.length() > 0 ? error : String("Failed to build config YAML"));
    return;
  }

  if(!system_config.saveSecretConfigYaml(SPIFFS, SPIFFS_SEC_CONFIG_PATH, sec_yaml, &error)){
    server.send(400, "text/plain", error.length() > 0 ? error : String("Invalid SC_SecConfig.yaml"));
    return;
  }
  if(!write_text_file_atomic(SPIFFS, SPIFFS_BASIC_CONFIG_PATH, basic_yaml, &error)){
    server.send(500, "text/plain", error.length() > 0 ? error : String("Failed to save SC_BasicConfig.yaml"));
    return;
  }
  if(!write_text_file_atomic(SPIFFS, SPIFFS_EX_CONFIG_PATH, ex_yaml, &error)){
    server.send(500, "text/plain", error.length() > 0 ? error : String("Failed to save SC_ExConfig.yaml"));
    return;
  }

  server.send(200, "application/json", String("{\"status\":\"ok\"}"));
}

void handle_config_restart() {
  server.send(200, "text/plain", String("Restarting"));
  delay(200);
  ESP.restart();
}


void init_web_server(void)
{
  // Files
  //
  server.on("/", handleRoot);
  server.on("/config.html", handle_config_html);
  server.on("/config.js", handle_config_js);
  server.on("/personalize.html", handle_personalize_html);
  server.on("/personalize.js", handle_personalize_js);


  // APIs
  //
  server.on("/speech", handle_speech);
  server.on("/face", handle_face);
  server.on("/chat", handle_chat);
  server.on("/role_set", HTTP_POST, handle_role_set);
  server.on("/role_get", handle_role_get);
  server.on("/memory_get", handle_memory_get);
  server.on("/memory_clear", handle_memory_clear);
  server.on("/config", HTTP_GET, handle_config_get);
  server.on("/config", HTTP_POST, handle_config_post);
  server.on("/config/restart", HTTP_POST, handle_config_restart);

  // Other
  //
  server.onNotFound(handleNotFound);
  server.on("/inline", [](){
    server.send(200, "text/plain", "this works as well");
  });

  server.begin();
  Serial.println("HTTP server started");
  //M5.Lcd.println("HTTP server started");  
}

void web_server_handle_client(void)
{
  server.handleClient();
}
