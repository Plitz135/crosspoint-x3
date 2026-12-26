#include "ZLibraryActivity.h"

#include <ArduinoJson.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <WiFi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <strings.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/HttpDownloader.h"
#include "util/PluginHttp.h"
#include "util/SavedWiFiConnect.h"

namespace {

constexpr char CREDENTIALS_PATH[] = "/.crosspoint/plugins/zlibrary/credentials.json";
constexpr char PLUGIN_DIR[] = "/.crosspoint/plugins/zlibrary";
constexpr char SESSION_PATH[] = "/.crosspoint/zlibrary-session.json";
constexpr char LAST_QUERY_PATH[] = "/.crosspoint/zlibrary-last.json";
constexpr char BOOK_DIR[] = "/Books/Z-Library";
constexpr size_t MAX_RESPONSE = 48 * 1024;
constexpr int SIDE_MARGIN = 20;
constexpr int ROW_H = 34;
// 5 (not 10) per page: a 10-book search response is ~28KB and the response
// String's geometric growth peaks at ~56KB transiently - above the ~50KB
// free heap this board has while the app holds a TLS session (OOM -> -1).
constexpr int RESULTS_PER_PAGE = 5;

// searchPage()/fetchSavedBooks() outcomes
enum SearchResultCode { SEARCH_OK, SEARCH_RELOGIN, SEARCH_FAIL };
// fetchProfile() outcomes
enum ProfileResultCode { PROFILE_OK, PROFILE_RELOGIN, PROFILE_FAIL };

constexpr int MENU_ITEMS = 4;  // Search / Favorites / Profile / Repeat last search

// Case-insensitive substring search.
bool containsInsensitive(const std::string& haystack, const char* needle) {
  const size_t n = strlen(needle);
  if (n == 0 || haystack.size() < n) return false;
  for (size_t i = 0; i + n <= haystack.size(); i++) {
    if (strncasecmp(haystack.c_str() + i, needle, n) == 0) return true;
  }
  return false;
}

// Truncates `text` with an ellipsis so it fits `maxWidth` pixels, without
// splitting a UTF-8 sequence.
std::string truncateToFit(GfxRenderer& renderer, int fontId, std::string text, int maxWidth) {
  if (text.empty() || renderer.getTextWidth(fontId, text.c_str()) <= maxWidth) return text;
  const char* ell = "...";
  while (text.size() > 1 && renderer.getTextWidth(fontId, (text + ell).c_str()) > maxWidth) {
    size_t cut = text.size() - 1;
    while (cut > 0 && ((static_cast<unsigned char>(text[cut])) & 0xC0) == 0x80) cut--;
    text.erase(cut);
  }
  return text + ell;
}

std::string trimSpaces(std::string s) {
  const size_t b = s.find_first_not_of(' ');
  if (b == std::string::npos) return "";
  const size_t e = s.find_last_not_of(' ');
  return s.substr(b, e - b + 1);
}

// Adds (or extends) a cookie inside the request headers.
void addCookieValue(pluginhttp::Headers& headers, const std::string& cookie) {
  for (auto& kv : headers) {
    if (strcasecmp(kv.first.c_str(), "cookie") == 0) {
      kv.second = kv.second.empty() ? cookie : kv.second + "; " + cookie;
      return;
    }
  }
  headers.emplace_back("Cookie", cookie);
}

// Value of a cookie (name=...) from the set-cookie response headers, or "".
std::string cookieFromResponse(const pluginhttp::Headers& response, const char* nameWithEquals) {
  const size_t n = strlen(nameWithEquals);
  for (const auto& kv : response) {
    if (strcasecmp(kv.first.c_str(), "set-cookie") != 0) continue;
    if (kv.second.compare(0, n, nameWithEquals) != 0) continue;
    const size_t semi = kv.second.find(';');
    return kv.second.substr(0, semi == std::string::npos ? kv.second.size() : semi);
  }
  return "";
}

// The DiamWall challenge page carries dwid=<hex> in plaintext; extract it.
std::string extractDwid(const String& body) {
  const int pos = body.indexOf("dwid=");
  if (pos < 0) return "";
  std::string val;
  for (size_t i = static_cast<size_t>(pos) + 5; i < body.length(); i++) {
    const char c = body.charAt(i);
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) {
      val += c;
    } else if (!val.empty()) {
      break;
    }
  }
  return val;
}

// Serial-trace one response: status + body prefix. Auth URLs stay unlogged.
// Zero-heap: %.*s reads the prefix straight from `out` - copying a multi-KB
// response String here crashed the device under TLS+response heap pressure
// (crash_report 2026-12-19: panic right after "wall retry -> 200").
void logResponse(const std::string& url, int status, const String& out) {
  if (url.find("login") != std::string::npos || url.find("password") != std::string::npos) {
    LOG_INF("ZLIB", "  (auth response, %u B)", static_cast<unsigned>(out.length()));
    return;
  }
  LOG_INF("ZLIB", "  status=%d %u B body: %.*s", status, static_cast<unsigned>(out.length()), 140,
          out.c_str());
}

// Field extraction WITHOUT composite is<>() checks: on JsonVariantConst copies
// (and pair-iteration values), is<JsonArray>/is<JsonObject> return false for
// EVERY value in this ArduinoJson build - host-verified with 7.4.2 and visible
// on-device as "Unexpected response" for responses that clearly contain books.
// Scalar is<>() and the operator| conversions stay correct (WeatherActivity
// pattern), so fields route through this helper and containers through
// as<T>() + isNull() instead.
std::string fieldAsString(JsonVariantConst v) {
  if (v.isNull()) return "";
  const char* s = v | "";
  if (s && *s) return s;
  const long long n = v | -1;
  if (n != -1) return std::to_string(n);
  return "";
}

}  // namespace

ZLibraryActivity::ZLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Z-Library", renderer, mappedInput) {}

ZLibraryActivity::~ZLibraryActivity() = default;

void ZLibraryActivity::onEnter() {
  Activity::onEnter();
  loadCredentials();
  loadSession();
  loadLastQuery();
  phase = PHASE_MAIN;
  workQueued = false;
  workTask = TASK_NONE;
  followUpTask = TASK_NONE;
  wifiResumeTask = TASK_NONE;
  wifiConnecting = false;
  books.clear();
  resultsAreFavorites = false;
  menuSel = 0;
  selection = 0;
  scrollOffset = 0;
  pageIndex = 1;
  pendingBookIndex = -1;
  statusMsg.clear();
  statusIsError = false;
  requestUpdate();
  // Auto-connect WiFi at launch: requests fired right after a fresh
  // association tend to fail (DNS/TLS not settled), so the radio gets the
  // whole time the user spends reading the menu. Menu stays interactive.
  startWifiAutoConnect(TASK_NONE);
  if (!haveCredentials) {
    setStatus("No account configured");
    promptCredentials();
  }
}

void ZLibraryActivity::onExit() {
  Activity::onExit();
  // Free the TLS session between visits (it holds ~17KB of record buffers);
  // the saved session file spares a re-login on the next visit.
  httpSession.reset();
}

bool ZLibraryActivity::preventAutoSleep() {
  return phase == PHASE_DOWNLOAD || phase == PHASE_WIFI || wifiConnecting;
}

// --- credentials & session persistence -------------------------------------

void ZLibraryActivity::loadCredentials() {
  haveCredentials = false;
  baseUrl.clear();
  email.clear();
  password.clear();
  if (!Storage.exists(CREDENTIALS_PATH)) return;
  const String json = Storage.readFile(CREDENTIALS_PATH);
  if (json.isEmpty()) return;
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return;
  if (const char* v = doc["baseUrl"]) baseUrl = v;
  if (const char* v = doc["email"]) email = v;
  if (const char* v = doc["password"]) password = v;
  while (!baseUrl.empty() && baseUrl.back() == '/') baseUrl.pop_back();
  haveCredentials = !baseUrl.empty() && !email.empty() && !password.empty() &&
                    baseUrl.rfind("https://", 0) == 0;
}

void ZLibraryActivity::saveCredentials() {
  Storage.mkdir("/.crosspoint");
  Storage.mkdir(PLUGIN_DIR);
  JsonDocument doc;
  doc["baseUrl"] = baseUrl;
  doc["email"] = email;
  doc["password"] = password;
  String json;
  serializeJson(doc, json);
  auto file = Storage.open(CREDENTIALS_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(json.c_str());
    file.close();
  }
}

void ZLibraryActivity::loadSession() {
  haveSession = false;
  sessionUserId.clear();
  sessionUserKey.clear();
  if (!Storage.exists(SESSION_PATH)) return;
  const String json = Storage.readFile(SESSION_PATH);
  if (json.isEmpty()) return;
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return;
  sessionUserId = pluginhttp::variantToString(doc["userId"]);
  sessionUserKey = pluginhttp::variantToString(doc["userKey"]);
  haveSession = !sessionUserId.empty() && !sessionUserKey.empty();
}

void ZLibraryActivity::saveSession() {
  JsonDocument doc;
  doc["userId"] = sessionUserId;
  doc["userKey"] = sessionUserKey;
  String json;
  serializeJson(doc, json);
  Storage.mkdir("/.crosspoint");
  auto file = Storage.open(SESSION_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(json.c_str());
    file.close();
  }
}

void ZLibraryActivity::clearSession() {
  haveSession = false;
  sessionUserId.clear();
  sessionUserKey.clear();
  JsonDocument doc;
  String json;
  serializeJson(doc, json);
  Storage.mkdir("/.crosspoint");
  auto file = Storage.open(SESSION_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(json.c_str());
    file.close();
  }
}

void ZLibraryActivity::loadLastQuery() {
  lastQuery.clear();
  if (!Storage.exists(LAST_QUERY_PATH)) return;
  const String json = Storage.readFile(LAST_QUERY_PATH);
  if (json.isEmpty()) return;
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return;
  lastQuery = pluginhttp::variantToString(doc["query"]);
}

void ZLibraryActivity::saveLastQuery() {
  JsonDocument doc;
  doc["query"] = lastQuery;
  String json;
  serializeJson(doc, json);
  Storage.mkdir("/.crosspoint");
  auto file = Storage.open(LAST_QUERY_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.print(json.c_str());
    file.close();
  }
}

void ZLibraryActivity::setStatus(const std::string& msg, bool isError) {
  statusMsg = msg;
  statusIsError = isError;
  requestUpdate();
}

// --- task scheduling (WiFi-gated, one blocking request per loop pass) ------

// Background WiFi auto-connect. resumeTask == TASK_NONE: connect-only (launch
// time, menu stays usable); otherwise the task starts once associated and
// PHASE_WIFI shows the waiting screen. Already-connecting runs are reused.
void ZLibraryActivity::startWifiAutoConnect(Task resumeTask) {
  if (WiFi.status() == WL_CONNECTED) return;
  if (!wifiConnecting) {
    if (!SavedWiFi::startConnect()) {
      setStatus("No saved WiFi - connect in Settings", true);
      requestUpdate();
      return;
    }
    wifiConnecting = true;
    wifiDeadlineMs = millis() + 25000;
    if (resumeTask == TASK_NONE) setStatus("Connecting to WiFi...");
  }
  wifiResumeTask = resumeTask;
  if (resumeTask != TASK_NONE) phase = PHASE_WIFI;
  requestUpdate();
}

void ZLibraryActivity::startWork(Task task) {
  if (WiFi.status() == WL_CONNECTED) {
    beginWork(task);
    return;
  }
  // Radio down or still connecting: fetch now would fail (WeatherActivity
  // crash-safety pattern) - connect first, then run the task.
  startWifiAutoConnect(task);
}

void ZLibraryActivity::beginWork(Task task) {
  workTask = task;
  workQueued = true;
  phase = (task == TASK_DOWNLOAD) ? PHASE_DOWNLOAD : PHASE_WORK;
  requestUpdate();
}

bool ZLibraryActivity::tlsRoom() {
  return ESP.getFreeHeap() >= HttpDownloader::MIN_TLS_FREE_HEAP &&
         ESP.getMaxAllocHeap() >= HttpDownloader::MIN_TLS_MAX_ALLOC;
}

// --- HTTP with DiamWall retry ----------------------------------------------

// One pluginhttp request with up to two DiamWall retries:
//   hop 1: 3xx + __diamwall cookie -> replay with that cookie
//   hop 2: challenge page (e.g. HTTP 517) exposing dwid=<hex> in plaintext
//          -> replay once more with wall + dwid cookies
// Returns the final HTTP status, -1 on transport failure. Every hop is
// traced to the serial log (request line + status + body prefix).
int ZLibraryActivity::apiCall(const std::string& method, const std::string& url, const std::string& body,
                              const std::vector<std::pair<std::string, std::string>>& headers, String& out,
                              std::vector<std::pair<std::string, std::string>>* respHeaders) {
  if (!httpSession) {
    httpSession.reset(new (std::nothrow) freeink::SecureHttpClient());
    if (!httpSession) return -1;
  }
  pluginhttp::Headers reqHeaders(headers.begin(), headers.end());
  pluginhttp::Headers response;
  out.remove(0);
  int status = pluginhttp::request(httpSession.get(), url, method, body, reqHeaders, out, MAX_RESPONSE, &response,
                                   nullptr);
  LOG_INF("ZLIB", "api %s %s -> %d", method.c_str(), url.c_str(), status);
  logResponse(url, status, out);

  if (status >= 300 && status < 400) {
    const std::string wall = cookieFromResponse(response, "__diamwall=");
    if (!wall.empty()) {
      pluginhttp::Headers retry(reqHeaders);
      addCookieValue(retry, wall);
      pluginhttp::Headers retryResp;
      out.remove(0);
      status = pluginhttp::request(httpSession.get(), url, method, body, retry, out, MAX_RESPONSE, &retryResp,
                                   nullptr);
      LOG_INF("ZLIB", "  wall retry -> %d", status);
      logResponse(url, status, out);
      response = retryResp;
    }
  }

  if (status >= 300) {
    const std::string dwid = extractDwid(out);
    if (!dwid.empty()) {
      pluginhttp::Headers retry(reqHeaders);
      const std::string wall = cookieFromResponse(response, "__diamwall=");
      if (!wall.empty()) addCookieValue(retry, wall);
      addCookieValue(retry, "dwid=" + dwid);
      pluginhttp::Headers retryResp;
      out.remove(0);
      status = pluginhttp::request(httpSession.get(), url, method, body, retry, out, MAX_RESPONSE, &retryResp,
                                   nullptr);
      LOG_INF("ZLIB", "  dwid retry -> %d", status);
      logResponse(url, status, out);
      response = retryResp;
    }
  }

  if (respHeaders) *respHeaders = response;
  return status;
}

// Mirrors plugin.js sessionFromResponse: the session rides in the user object
// (EAPI) or in Set-Cookie headers (RPC login).
bool ZLibraryActivity::extractSession(
    JsonDocument& doc, const std::vector<std::pair<std::string, std::string>>& respHeaders) {
  // Container detection via isNull()/as() - is<JsonObject>() is unreliable on
  // const variants in this build (see fieldAsString).
  JsonVariantConst user = doc["user"];
  if (user.isNull()) {
    JsonVariantConst resp = doc["response"];
    if (!resp.isNull()) {
      user = resp["user"];
      if (user.isNull()) user = resp;
    } else {
      JsonVariantConst data = doc["data"];
      if (!data.isNull()) {
        user = data["user"];
        if (user.isNull()) user = data;
      } else {
        user = doc;
      }
    }
  }
  std::string userId = fieldAsString(user["remix_userid"]);
  if (userId.empty()) userId = fieldAsString(user["id"]);
  if (userId.empty()) userId = fieldAsString(user["user_id"]);
  std::string userKey = fieldAsString(user["remix_userkey"]);
  if (userKey.empty()) userKey = fieldAsString(user["userKey"]);
  if (userKey.empty()) userKey = fieldAsString(user["user_key"]);

  for (const auto& kv : respHeaders) {
    if (strcasecmp(kv.first.c_str(), "set-cookie") != 0) continue;
    const size_t eq = kv.second.find('=');
    if (eq == std::string::npos) continue;
    std::string name = kv.second.substr(0, eq);
    const size_t semi = kv.second.find(';', eq);
    std::string value = kv.second.substr(eq + 1, semi == std::string::npos ? std::string::npos : semi - eq - 1);
    name = trimSpaces(name);
    value = trimSpaces(value);
    if (name == "remix_userid" && userId.empty()) userId = value;
    if (name == "remix_userkey" && userKey.empty()) userKey = value;
  }
  if (userId.empty() || userKey.empty()) return false;
  sessionUserId = userId;
  sessionUserKey = userKey;
  return true;
}

bool ZLibraryActivity::login() {
  if (!haveCredentials || baseUrl.empty() || email.empty() || password.empty()) {
    setStatus("No account configured - OK to set it up", true);
    return false;
  }
  const std::string form = "email=" + urlEncodeForm(email) + "&password=" + urlEncodeForm(password);
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"Accept", "application/json"},
      {"Content-Type", "application/x-www-form-urlencoded; charset=UTF-8"},
      {"X-Requested-With", "XMLHttpRequest"},
      {"User-Agent", "CrossPoint-ZLibrary/0.1"},
  };
  String out;
  std::vector<std::pair<std::string, std::string>> respHeaders;

  // EAPI first: on mirrors where it answers directly it avoids the walled
  // rpc.php round trip entirely.
  int status = apiCall("POST", baseUrl + "/eapi/user/login", form, headers, out, &respHeaders);
  if (status >= 200 && status < 300) {
    JsonDocument doc;
    if (deserializeJson(doc, out) == DeserializationError::Ok && extractSession(doc, respHeaders)) {
      haveSession = true;
      saveSession();
      setStatus("Signed in");
      return true;
    }
  }
  // RPC fallback (the maintained KOReader plugin prefers it because EAPI has
  // rejected valid accounts on some domains). apiCall retries through DiamWall.
  out.clear();
  respHeaders.clear();
  status = apiCall("POST", baseUrl + "/rpc.php", form, headers, out, &respHeaders);
  if (status >= 200 && status < 300) {
    JsonDocument doc;
    if (deserializeJson(doc, out) == DeserializationError::Ok && extractSession(doc, respHeaders)) {
      haveSession = true;
      saveSession();
      setStatus("Signed in");
      return true;
    }
  }
  const std::string detail =
      (status >= 200 && status < 300) ? "no session in response" : ("HTTP " + std::to_string(status));
  setStatus("Sign-in failed (" + detail + ") - check address and account", true);
  return false;
}

int ZLibraryActivity::searchPage(int page) {
  const std::string form = "message=" + urlEncodeForm(pendingQuery) + "&page=" + std::to_string(page) +
                           "&limit=" + std::to_string(RESULTS_PER_PAGE) + "&extensions%5B%5D=epub";
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"Accept", "application/json"},
      {"Content-Type", "application/x-www-form-urlencoded; charset=UTF-8"},
      {"User-Agent", "CrossPoint-ZLibrary/0.1"},
      {"Cookie", "remix_userid=" + sessionUserId + "; remix_userkey=" + sessionUserKey},
  };
  lastQuery = pendingQuery;
  saveLastQuery();
  String out;
  const int status = apiCall("POST", baseUrl + "/eapi/book/search", form, headers, out, nullptr);
  return parseBooksResponse(status, out);
}

// Favorites: the saved-books shelf of the logged-in account. Same book shape
// as search results, so the list + download path is shared.
int ZLibraryActivity::fetchSavedBooks(int page) {
  char url[256];
  snprintf(url, sizeof(url), "%s/eapi/user/book/saved?page=%d&limit=%d", baseUrl.c_str(), page, RESULTS_PER_PAGE);
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"Accept", "application/json"},
      {"User-Agent", "CrossPoint-ZLibrary/0.1"},
      {"Cookie", "remix_userid=" + sessionUserId + "; remix_userkey=" + sessionUserKey},
      {"remix-userid", sessionUserId},
      {"remix-userkey", sessionUserKey},
  };
  String out;
  const int status = apiCall("GET", url, "", headers, out, nullptr);
  return parseBooksResponse(status, out);
}

// Download history: books already downloaded through the account. Same shape
// and path as favorites - useful to spot duplicates before downloading again.
int ZLibraryActivity::fetchDownloadedBooks(int page) {
  char url[256];
  snprintf(url, sizeof(url), "%s/eapi/user/book/downloaded?page=%d&limit=%d", baseUrl.c_str(), page,
           RESULTS_PER_PAGE);
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"Accept", "application/json"},
      {"User-Agent", "CrossPoint-ZLibrary/0.1"},
      {"Cookie", "remix_userid=" + sessionUserId + "; remix_userkey=" + sessionUserKey},
      {"remix-userid", sessionUserId},
      {"remix-userkey", sessionUserKey},
  };
  String out;
  const int status = apiCall("GET", url, "", headers, out, nullptr);
  return parseBooksResponse(status, out);
}

// Shared parsing for search + favorites responses: auth failures map to
// RELOGIN (one retry via a fresh login), everything else fills the book list.
int ZLibraryActivity::parseBooksResponse(int status, const String& out) {
  if (status < 0) {
    // -1 = transport failure, truncation or OOM (see PluginHttp.h).
    setStatus(WiFi.status() == WL_CONNECTED ? "Request failed - WiFi/TLS/memory" : "WiFi lost - try again", true);
    return SEARCH_FAIL;
  }
  if (status == 401 || status == 403) {
    setStatus("Session expired - signing in again");
    return SEARCH_RELOGIN;
  }
  JsonDocument doc;
  if (deserializeJson(doc, out) != DeserializationError::Ok) {
    LOG_INF("ZLIB", "parse: not JSON (HTTP %d)", status);
    setStatus("Bad response (HTTP " + std::to_string(status) + ")", true);
    return SEARCH_FAIL;
  }
  {
    // Trace the response shape: top-level key names only (value type checks
    // are unreliable on pair values in this build). Stack buffer, no heap.
    char keys[192];
    keys[0] = '\0';
    size_t kl = 0;
    for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
      if (kl + 40 >= sizeof(keys)) break;
      const int n = snprintf(keys + kl, sizeof(keys) - kl, "%s ", kv.key().c_str());
      if (n < 0) break;
      kl += static_cast<size_t>(n);
      if (kl >= sizeof(keys)) {
        kl = sizeof(keys) - 1;
        keys[kl] = '\0';
        break;
      }
    }
    LOG_INF("ZLIB", "parse: HTTP %d success=%d keys=[%s]", status, (doc["success"] | -1), keys);
  }
  if ((doc["success"] | 1) == 0) {
    std::string msg = fieldAsString(doc["error"]);
    if (msg.empty()) msg = fieldAsString(doc["message"]);
    if (msg.empty()) {
      JsonVariantConst resp = doc["response"];
      if (!resp.isNull()) msg = fieldAsString(resp["message"]);
    }
    if (containsInsensitive(msg, "login") || containsInsensitive(msg, "logged") ||
        containsInsensitive(msg, "auth") || containsInsensitive(msg, "session")) {
      setStatus("Session expired - signing in again");
      return SEARCH_RELOGIN;
    }
    setStatus(msg.empty() ? "Rejected (HTTP " + std::to_string(status) + ")" : msg, true);
    return SEARCH_FAIL;
  }
  // Container detection via as<T>() + isNull() - is<JsonArray>() is unreliable
  // on copied const variants (see fieldAsString above).
  JsonArrayConst arr = doc["books"].as<JsonArrayConst>();
  if (arr.isNull()) {
    JsonVariantConst data = doc["data"];
    if (!data.isNull()) arr = data["books"].as<JsonArrayConst>();
  }
  if (arr.isNull()) {
    JsonVariantConst resp = doc["response"];
    if (!resp.isNull()) arr = resp["books"].as<JsonArrayConst>();
  }
  if (arr.isNull()) {
    LOG_INF("ZLIB", "parse: no books array found");
    setStatus("Unexpected response", true);
    return SEARCH_FAIL;
  }
  books.clear();
  for (JsonVariantConst item : arr) {
    // Saved-book entries may wrap the book object ("book": {...}).
    JsonVariantConst src = item;
    JsonVariantConst wrapped = item["book"];
    if (!wrapped.isNull()) src = wrapped;
    Book book;
    book.id = fieldAsString(src["id"]);
    book.hash = fieldAsString(src["hash"]);
    book.title = fieldAsString(src["title"]);
    book.author = fieldAsString(src["author"]);
    book.sizeText = fieldAsString(src["filesizeString"]);
    if (book.id.empty() || book.hash.empty() || book.title.empty()) continue;
    books.push_back(std::move(book));
  }
  LOG_INF("ZLIB", "parse: %u book(s) parsed", static_cast<unsigned>(books.size()));
  if (books.empty()) {
    setStatus("Nothing here yet");
    return SEARCH_OK;
  }
  setStatus(std::to_string(books.size()) + " book" + (books.size() == 1 ? "" : "s") + " on this page");
  return SEARCH_OK;
}

// Profile: name/e-mail of the logged-in account (informational).
int ZLibraryActivity::fetchProfile() {
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"Accept", "application/json"},
      {"User-Agent", "CrossPoint-ZLibrary/0.1"},
      {"Cookie", "remix_userid=" + sessionUserId + "; remix_userkey=" + sessionUserKey},
      {"remix-userid", sessionUserId},
      {"remix-userkey", sessionUserKey},
  };
  String out;
  const int status = apiCall("GET", baseUrl + "/eapi/user/profile", "", headers, out, nullptr);
  if (status < 0) {
    setStatus(WiFi.status() == WL_CONNECTED ? "Profile failed - WiFi/TLS/memory" : "WiFi lost - try again", true);
    return PROFILE_FAIL;
  }
  if (status == 401 || status == 403) {
    setStatus("Session expired - signing in again");
    return PROFILE_RELOGIN;
  }
  if (status < 200 || status >= 300) {
    setStatus("Profile failed (HTTP " + std::to_string(status) + ")", true);
    return PROFILE_FAIL;
  }
  JsonDocument doc;
  if (deserializeJson(doc, out) != DeserializationError::Ok) {
    setStatus("Profile failed - bad response", true);
    return PROFILE_FAIL;
  }
  // isNull()/as() container detection (is<JsonObject>() unreliable here).
  JsonVariantConst user = doc["user"];
  if (user.isNull()) {
    JsonVariantConst data = doc["data"];
    if (!data.isNull()) {
      user = data["user"];
      if (user.isNull()) user = data;
    } else {
      user = doc;
    }
  }
  profileName = fieldAsString(user["name"]);
  if (profileName.empty()) profileName = fieldAsString(user["username"]);
  profileEmail = fieldAsString(user["email"]);
  LOG_INF("ZLIB", "profile: nameLen=%u emailLen=%u", static_cast<unsigned>(profileName.length()),
          static_cast<unsigned>(profileEmail.length()));
  if (profileEmail.empty()) profileEmail = email;
  if (profileName.empty() && profileEmail.empty()) {
    setStatus("No profile data returned", true);
    return PROFILE_FAIL;
  }
  return PROFILE_OK;
}

// Session-aware task start: favorites/profile (and search without a cached
// session) log in first, then continue via followUpTask.
void ZLibraryActivity::startBooksTask(Task task) {
  if (!haveSession) {
    followUpTask = task;
    loginRetried = false;
    startWork(TASK_LOGIN);
    return;
  }
  startWork(task);
}

bool ZLibraryActivity::fetchDownloadLink(const Book& book) {
  const std::string url = baseUrl + "/eapi/book/" + pluginhttp::escapeUrl(book.id) + "/" +
                          pluginhttp::escapeUrl(book.hash) + "/file";
  const std::vector<std::pair<std::string, std::string>> headers = {
      {"Accept", "application/json"},
      {"User-Agent", "CrossPoint-ZLibrary/0.1"},
      {"Cookie", "remix_userid=" + sessionUserId + "; remix_userkey=" + sessionUserKey},
  };
  String out;
  const int status = apiCall("GET", url, "", headers, out, nullptr);
  if (status < 200 || status >= 300) {
    setStatus("Download link failed (HTTP " + std::to_string(status) + ")", true);
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, out) != DeserializationError::Ok) {
    setStatus("Download link failed - bad response", true);
    return false;
  }
  // as<JsonObjectConst>()/isNull() container detection (is<>() unreliable here).
  std::string link;
  JsonObjectConst file = doc["file"].as<JsonObjectConst>();
  if (!file.isNull()) link = fieldAsString(file["downloadLink"]);
  if (link.empty()) link = fieldAsString(doc["downloadLink"]);
  if (link.empty()) link = fieldAsString(doc["url"]);
  if (link.empty()) link = fieldAsString(doc["link"]);
  if (link.empty()) {
    std::string msg = fieldAsString(doc["error"]);
    if (msg.empty()) msg = fieldAsString(doc["message"]);
    LOG_INF("ZLIB", "dllink: no link in response (HTTP %d)", status);
    setStatus(msg.empty() ? "Service returned no download link" : msg, true);
    return false;
  }
  // Relative links resolve against the service base (mirrors plugin.js).
  if (link.rfind("http://", 0) != 0 && link.rfind("https://", 0) != 0) {
    std::string base = baseUrl;
    if (!link.empty() && link.front() == '/') link.erase(link.begin());
    link = base + "/" + link;
  }
  if (link.rfind("https://", 0) != 0) {
    setStatus("Unsafe download address - refused", true);
    return false;
  }
  downloadUrl = link;
  return true;
}

bool ZLibraryActivity::downloadBook(const Book& book) {
  Storage.mkdir("/Books");
  Storage.mkdir(BOOK_DIR);
  downloadDest = std::string(BOOK_DIR) + "/" + safeFilePart(book.title) + ".epub";
  // Rebuildable SD-font caches can hold tens of KB the TLS session needs for
  // a multi-MB file (CatalogActivity pattern); refuse to start below the floor.
  httpSession.reset();
  if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  if (ESP.getFreeHeap() < HttpDownloader::MIN_TLS_FREE_HEAP ||
      ESP.getMaxAllocHeap() < HttpDownloader::MIN_TLS_MAX_ALLOC) {
    LOG_INF("ZLIB", "download low mem: free=%u max=%u", static_cast<unsigned>(ESP.getFreeHeap()),
            static_cast<unsigned>(ESP.getMaxAllocHeap()));
    setStatus("Low memory - retry shortly", true);
    return false;
  }
  cancelDownload = false;
  downloadProgress = downloadTotal = 0;
  lastRenderedPercent = -1;
  lastProgressUpdateMs = 0;
  const std::vector<HttpDownloader::Header> headers = {{"User-Agent", "CrossPoint-ZLibrary/0.1"}};
  const auto result = HttpDownloader::downloadToFile(
      downloadUrl, downloadDest,
      [this](size_t downloaded, size_t total) { onDownloadProgress(downloaded, total); }, &cancelDownload, "", "",
      headers);
  if (result == HttpDownloader::OK) {
    setStatus("Saved to " + downloadDest);
    return true;
  }
  if (result == HttpDownloader::ABORTED) {
    setStatus("Download cancelled");
    return true;
  }
  const int httpStatus = HttpDownloader::lastStatus();
  setStatus("Download failed" + (httpStatus > 0 ? " (HTTP " + std::to_string(httpStatus) + ")" : std::string()),
            true);
  return false;
}

// Rendered by the separate render task while downloadToFile blocks the main
// loop (CatalogActivity pattern): pump input for cancel, throttle redraws.
void ZLibraryActivity::onDownloadProgress(const size_t downloaded, const size_t total) {
  downloadProgress = downloaded;
  downloadTotal = total;
  mappedInput.update(true);
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) cancelDownload = true;
  const int percent =
      total > 0 ? static_cast<int>(static_cast<uint64_t>(downloaded) * 100 / total) : 0;
  const unsigned long now = millis();
  if (percent >= 100 || lastRenderedPercent < 0 || percent >= lastRenderedPercent + 5 ||
      now - lastProgressUpdateMs >= 5000) {
    lastRenderedPercent = percent;
    lastProgressUpdateMs = now;
    requestUpdate(true);
  }
}

// --- task execution ---------------------------------------------------------

bool ZLibraryActivity::runTask() {
  switch (workTask) {
    case TASK_LOGIN: {
      if (!login()) return false;
      if (followUpTask != TASK_NONE) {
        const Task next = followUpTask;
        followUpTask = TASK_NONE;
        beginWork(next);  // next loop pass, so the frame reaches the panel
        return true;
      }
      phase = PHASE_MAIN;
      return true;
    }
    case TASK_SEARCH: {
      const int result = searchPage(pageIndex);
      if (result == SEARCH_OK) {
        resultsAreFavorites = false;
        resultsAreDownloads = false;
        phase = PHASE_RESULTS;
        selection = 0;
        scrollOffset = 0;
        return true;
      }
      if (result == SEARCH_RELOGIN && !loginRetried) {
        loginRetried = true;
        followUpTask = TASK_SEARCH;
        clearSession();
        beginWork(TASK_LOGIN);
        return true;
      }
      return false;
    }
    case TASK_FAVORITES: {
      const int result = fetchSavedBooks(pageIndex);
      if (result == SEARCH_OK) {
        resultsAreFavorites = true;
        resultsAreDownloads = false;
        phase = PHASE_RESULTS;
        selection = 0;
        scrollOffset = 0;
        return true;
      }
      if (result == SEARCH_RELOGIN && !loginRetried) {
        loginRetried = true;
        followUpTask = TASK_FAVORITES;
        clearSession();
        beginWork(TASK_LOGIN);
        return true;
      }
      return false;
    }
    case TASK_DOWNLOADS: {
      const int result = fetchDownloadedBooks(pageIndex);
      if (result == SEARCH_OK) {
        resultsAreFavorites = false;
        resultsAreDownloads = true;
        phase = PHASE_RESULTS;
        selection = 0;
        scrollOffset = 0;
        return true;
      }
      if (result == SEARCH_RELOGIN && !loginRetried) {
        loginRetried = true;
        followUpTask = TASK_DOWNLOADS;
        clearSession();
        beginWork(TASK_LOGIN);
        return true;
      }
      return false;
    }
    case TASK_PROFILE: {
      const int result = fetchProfile();
      if (result == PROFILE_OK) {
        phase = PHASE_PROFILE;
        return true;
      }
      if (result == PROFILE_RELOGIN && !loginRetried) {
        loginRetried = true;
        followUpTask = TASK_PROFILE;
        clearSession();
        beginWork(TASK_LOGIN);
        return true;
      }
      return false;
    }
    case TASK_DL_LINK: {
      if (pendingBookIndex < 0 || pendingBookIndex >= static_cast<int>(books.size())) {
        phase = PHASE_MAIN;
        return false;
      }
      if (!fetchDownloadLink(books[pendingBookIndex])) return false;
      // The API session's SSL context + record buffers (~30-50KB) would make
      // the download preflight fail with "Low memory" - free it first.
      httpSession.reset();
      beginWork(TASK_DOWNLOAD);
      return true;
    }
    case TASK_DOWNLOAD: {
      if (pendingBookIndex < 0 || pendingBookIndex >= static_cast<int>(books.size())) {
        phase = PHASE_MAIN;
        return false;
      }
      const bool ok = downloadBook(books[pendingBookIndex]);
      pendingBookIndex = -1;
      phase = PHASE_MAIN;
      return ok;
    }
  }
  phase = PHASE_MAIN;
  return false;
}

// --- input ------------------------------------------------------------------

void ZLibraryActivity::loop() {
  buttonNavigator.onNextPress([this] { moveSelection(+1); });
  buttonNavigator.onPreviousPress([this] { moveSelection(-1); });

  // Idle states hold no TLS session: the wolfSSL record buffers alone cost
  // ~35-50KB and this board runs with ~50KB free while the app is open.
  // The session is rebuilt on the next task (one extra handshake, no
  // measurable fragmentation at this request rate).
  if (httpSession && (phase == PHASE_MAIN || phase == PHASE_RESULTS)) httpSession.reset();

  // Global WiFi watcher: resolves the auto-connect in ANY phase (a launch-time
  // connect keeps the menu interactive; a task-triggered one resumes the task).
  if (wifiConnecting) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiConnecting = false;
      if (wifiResumeTask != TASK_NONE) {
        const Task resume = wifiResumeTask;
        wifiResumeTask = TASK_NONE;
        beginWork(resume);
        return;
      }
      setStatus("WiFi connected");
      requestUpdate();
    } else if (millis() >= wifiDeadlineMs) {
      wifiConnecting = false;
      if (phase == PHASE_WIFI) {
        phase = PHASE_MAIN;
        wifiResumeTask = TASK_NONE;
      }
      setStatus("WiFi connect failed - check Settings > Network", true);
      requestUpdate();
      return;
    }
  }

  if (phase == PHASE_WIFI) {
    // Pure wait state; the watcher above fires the resume task or errors out.
    if (!wifiConnecting && wifiResumeTask == TASK_NONE) {
      phase = PHASE_MAIN;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      wifiResumeTask = TASK_NONE;
      phase = PHASE_MAIN;
      requestUpdate();
    }
    return;
  }

  if (workQueued) {
    workQueued = false;
    if (phase != PHASE_WORK && phase != PHASE_DOWNLOAD) return;  // stale
    // Font caches are rebuildable and can hold tens of KB the TLS session
    // needs; release them before the heap preflight.
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
    if (!tlsRoom()) {
      LOG_INF("ZLIB", "task low mem: free=%u max=%u", static_cast<unsigned>(ESP.getFreeHeap()),
              static_cast<unsigned>(ESP.getMaxAllocHeap()));
      phase = PHASE_MAIN;
      setStatus("Low memory - retry shortly", true);
      requestUpdate();
      return;
    }
    const bool ok = runTask();
    if (!ok && phase == PHASE_WORK) {
      phase = PHASE_MAIN;
    }
    // Always repaint after a task: a success path that only changes the phase
    // (profile did exactly that) otherwise freezes on the "Loading..." frame,
    // because beginWork's deferred update flag was already consumed by it.
    requestUpdate();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (phase == PHASE_RESULTS || phase == PHASE_PROFILE) {
      phase = PHASE_MAIN;
      requestUpdate();
      return;
    }
    finish();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (phase == PHASE_MAIN) {
      if (!haveCredentials) {
        promptCredentials();
        return;
      }
      switch (menuSel) {
        case 1: startBooksTask(TASK_FAVORITES); break;
        case 2: startBooksTask(TASK_DOWNLOADS); break;
        case 3: {
          if (lastQuery.empty()) {
            setStatus("No search saved yet", true);
            requestUpdate();
            return;
          }
          pendingQuery = lastQuery;
          pageIndex = 1;
          selection = 0;
          scrollOffset = 0;
          loginRetried = false;
          startBooksTask(TASK_SEARCH);
          break;
        }
        default: promptQuery(); break;
      }
      return;
    }
    if (phase == PHASE_RESULTS) {
      openSelected();
      return;
    }
    if (phase == PHASE_PROFILE) {
      phase = PHASE_MAIN;
      requestUpdate();
      return;
    }
  }
}

void ZLibraryActivity::moveSelection(int delta) {
  if (phase == PHASE_MAIN) {
    menuSel = (delta > 0) ? ButtonNavigator::nextIndex(menuSel, MENU_ITEMS)
                          : ButtonNavigator::previousIndex(menuSel, MENU_ITEMS);
    requestUpdate();
    return;
  }
  if (phase != PHASE_RESULTS) return;
  const int total = rowCount();
  if (total == 0) return;
  selection =
      (delta > 0) ? ButtonNavigator::nextIndex(selection, total) : ButtonNavigator::previousIndex(selection, total);
  requestUpdate();
}

int ZLibraryActivity::rowCount() const {
  return static_cast<int>(books.size()) + (hasPrevPage ? 1 : 0) + (hasNextPage ? 1 : 0);
}

int ZLibraryActivity::rowBookIndex(int row) const {
  const int off = hasPrevPage ? 1 : 0;
  if (row < off || row >= off + static_cast<int>(books.size())) return -1;
  return row - off;
}

void ZLibraryActivity::openSelected() {
  const int total = rowCount();
  if (total == 0) return;
  if (hasPrevPage && selection == 0) {
    pageIndex--;
    startWork(resultsAreFavorites   ? TASK_FAVORITES
              : resultsAreDownloads ? TASK_DOWNLOADS
                                    : TASK_SEARCH);
    return;
  }
  if (hasNextPage && selection == total - 1) {
    pageIndex++;
    startWork(resultsAreFavorites   ? TASK_FAVORITES
              : resultsAreDownloads ? TASK_DOWNLOADS
                                    : TASK_SEARCH);
    return;
  }
  const int bookIdx = rowBookIndex(selection);
  if (bookIdx < 0) return;
  pendingBookIndex = bookIdx;
  startWork(TASK_DL_LINK);
}

// --- keyboard prompts -------------------------------------------------------

void ZLibraryActivity::promptQuery() {
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "Search Z-Library", "", 80, InputType::Text),
      [this](const ActivityResult& result) {
        if (result.isCancelled) {
          requestUpdate();
          return;
        }
        const auto& kr = std::get<KeyboardResult>(result.data);
        const std::string query = trimSpaces(kr.text);
        if (query.empty()) {
          requestUpdate();
          return;
        }
        pendingQuery = query;
        pageIndex = 1;
        selection = 0;
        scrollOffset = 0;
        loginRetried = false;
        startBooksTask(TASK_SEARCH);
      });
}

void ZLibraryActivity::promptCredentials() { promptCredentialsStep(0); }

void ZLibraryActivity::promptCredentialsStep(int step) {
  struct Step {
    std::string title;
    InputType type;
    std::string initial;
    size_t maxLen;
  };
  const Step steps[3] = {
      {"Z-Library address", InputType::Url, baseUrl, 64},
      {"Account email", InputType::Text, email, 64},
      {"Account password", InputType::Password, password, 64},
  };
  if (step < 0 || step > 2) return;
  const Step& s = steps[step];
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, s.title, s.initial, s.maxLen, s.type),
      [this, step](const ActivityResult& result) {
        if (result.isCancelled) {
          if (step == 0) setStatus("Setup cancelled - OK to retry", true);
          requestUpdate();
          return;
        }
        const auto& kr = std::get<KeyboardResult>(result.data);
        std::string value = trimSpaces(kr.text);
        while (!value.empty() && (value.back() == ' ' || value.back() == '/')) value.pop_back();
        if (step == 0) {
          if (value.rfind("https://", 0) != 0 || value.size() <= 8) {
            setStatus("Address must start with https://", true);
            requestUpdate();
            return;
          }
          baseUrl = value;
          promptCredentialsStep(1);
          return;
        }
        if (step == 1) {
          if (value.empty() || value.find('@') == std::string::npos) {
            setStatus("Email looks incomplete", true);
            requestUpdate();
            return;
          }
          email = value;
          promptCredentialsStep(2);
          return;
        }
        if (value.empty()) {
          setStatus("Password empty", true);
          requestUpdate();
          return;
        }
        password = value;
        haveCredentials = true;
        saveCredentials();
        setStatus("Account saved - OK to search");
        requestUpdate();
      });
}

// --- helpers ----------------------------------------------------------------

std::string ZLibraryActivity::urlEncodeForm(const std::string& value) {
  static const char hex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(value.size() * 3);
  for (const char ch : value) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

std::string ZLibraryActivity::safeFilePart(const std::string& value) {
  std::string cleaned;
  cleaned.reserve(value.size());
  for (const char ch : value) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c <= 0x1f || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
        c == '|') {
      cleaned += '_';
    } else {
      cleaned += ch;
    }
  }
  const size_t b = cleaned.find_first_not_of(' ');
  if (b == std::string::npos) return "book";
  const size_t e = cleaned.find_last_not_of(' ');
  cleaned = cleaned.substr(b, e - b + 1);
  while (!cleaned.empty() && (cleaned.back() == '.' || cleaned.back() == ' ')) cleaned.pop_back();
  // Cap at 96 bytes without splitting a UTF-8 sequence.
  if (cleaned.size() > 96) {
    size_t cut = 96;
    size_t p = cut;
    while (p > 0 && ((static_cast<unsigned char>(cleaned[p - 1])) & 0xC0) == 0x80) p--;
    if (p > 0) {
      const unsigned char lead = static_cast<unsigned char>(cleaned[p - 1]);
      int seqLen = 1;
      if ((lead & 0xE0) == 0xC0) seqLen = 2;
      else if ((lead & 0xF0) == 0xE0) seqLen = 3;
      else if ((lead & 0xF8) == 0xF0) seqLen = 4;
      if (static_cast<int>(p - 1) + seqLen > 96) cut = p - 1;
    }
    cleaned.resize(cut);
    cleaned += "...";
  }
  if (cleaned.empty()) cleaned = "book";
  return cleaned;
}

std::string ZLibraryActivity::formatBytes(size_t bytes) {
  char buf[32];
  if (bytes >= 1024 * 1024) {
    snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024) {
    snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
  } else {
    snprintf(buf, sizeof(buf), "%u B", static_cast<unsigned>(bytes));
  }
  return buf;
}

// --- rendering ---------------------------------------------------------------

void ZLibraryActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int W = renderer.getScreenWidth();
  const int H = renderer.getScreenHeight();

  renderer.drawCenteredText(UI_12_FONT_ID, metrics.topPadding + 6, "Z-Library", true, EpdFontFamily::BOLD);
  renderer.fillRect(SIDE_MARGIN, metrics.topPadding + 32, W - 2 * SIDE_MARGIN, 2, true);
  const int hintY = H - metrics.topPadding - metrics.buttonHintsHeight - 22;

  switch (phase) {
    case PHASE_WIFI: {
      renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 20, "Connecting to WiFi...", true);
      renderer.drawCenteredText(SMALL_FONT_ID, hintY, "Back: cancel", true);
      break;
    }
    case PHASE_WORK: {
      const char* label = "Working";
      switch (workTask) {
        case TASK_LOGIN: label = "Signing in"; break;
        case TASK_SEARCH: label = "Searching"; break;
        case TASK_FAVORITES: label = "Loading favorites"; break;
        case TASK_DOWNLOADS: label = "Loading downloads"; break;
        case TASK_DL_LINK: label = "Getting download link"; break;
        case TASK_PROFILE: label = "Loading profile"; break;
        default: break;
      }
      const char* dots[] = {".", "..", "..."};
      std::string text = label;
      text += dots[(millis() / 600) % 3];
      renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 10, text.c_str(), true);
      break;
    }
    case PHASE_DOWNLOAD: {
      std::string title;
      if (pendingBookIndex >= 0 && pendingBookIndex < static_cast<int>(books.size())) {
        title = books[pendingBookIndex].title;
      }
      if (!title.empty()) {
        renderer.drawCenteredText(UI_10_FONT_ID, H / 2 - 70,
                                  truncateToFit(renderer, UI_10_FONT_ID, title, W - 2 * SIDE_MARGIN - 20).c_str(),
                                  true, EpdFontFamily::BOLD);
      }
      const int percent =
          downloadTotal > 0 ? static_cast<int>(static_cast<uint64_t>(downloadProgress) * 100 / downloadTotal) : 0;
      char buf[48];
      snprintf(buf, sizeof(buf), "Downloading... %d%%", percent);
      renderer.drawCenteredText(UI_12_FONT_ID, H / 2 - 20, buf, true, EpdFontFamily::BOLD);
      // Progress bar
      const int barW = W - 2 * (SIDE_MARGIN + 40);
      const int barX = (W - barW) / 2;
      const int barY = H / 2 + 10;
      renderer.drawRect(barX, barY, barW, 24, true);
      int fill = downloadTotal > 0
                   ? static_cast<int>(static_cast<uint64_t>(downloadProgress) * (barW - 4) / downloadTotal)
                   : 0;
      if (fill > 2) renderer.fillRect(barX + 2, barY + 2, fill, 20, true);
      snprintf(buf, sizeof(buf), "%s / %s", formatBytes(downloadProgress).c_str(), formatBytes(downloadTotal).c_str());
      renderer.drawCenteredText(SMALL_FONT_ID, barY + 44, buf, true);
      renderer.drawCenteredText(SMALL_FONT_ID, hintY, "Back: cancel", true);
      break;
    }
    case PHASE_RESULTS: {
      char hdr[64];
      if (resultsAreFavorites) {
        snprintf(hdr, sizeof(hdr), "My favorites - Page %d", pageIndex);
      } else if (resultsAreDownloads) {
        snprintf(hdr, sizeof(hdr), "My downloads - Page %d", pageIndex);
      } else {
        snprintf(hdr, sizeof(hdr), "Page %d - %d result%s", pageIndex, static_cast<int>(books.size()),
                 books.size() == 1 ? "" : "s");
      }
      renderer.drawCenteredText(UI_10_FONT_ID, metrics.topPadding + 44, hdr, true);
      const int metaY = hintY - 26;
      const int listTop = metrics.topPadding + 78;
      const int listBottom = metaY - 10;
      const int rowsPerPage = std::max(1, (listBottom - listTop) / ROW_H);
      // Keep the selection visible.
      if (selection < scrollOffset) scrollOffset = selection;
      if (selection >= scrollOffset + rowsPerPage) scrollOffset = selection - rowsPerPage + 1;
      const int total = rowCount();
      const int maxTextW = W - 2 * SIDE_MARGIN - 24;
      for (int i = 0; i < rowsPerPage && scrollOffset + i < total; i++) {
        const int row = scrollOffset + i;
        const int y = listTop + i * ROW_H;
        const bool sel = (row == selection);
        std::string text;
        if (hasPrevPage && row == 0) {
          text = "<< Previous page";
        } else if (hasNextPage && row == total - 1) {
          text = "Next page >>";
        } else {
          const int bi = rowBookIndex(row);
          if (bi < 0) continue;
          text = books[bi].title;
        }
        if (sel) renderer.fillRect(SIDE_MARGIN, y - 5, W - 2 * SIDE_MARGIN, ROW_H - 7, true);
        const std::string shown = truncateToFit(renderer, UI_10_FONT_ID, text, maxTextW);
        renderer.drawText(UI_10_FONT_ID, SIDE_MARGIN + 10, y, shown.c_str(), !sel,
                          sel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      }
      // Meta line for the selected book.
      const int selBook = rowBookIndex(selection);
      if (selBook >= 0) {
        const Book& b = books[selBook];
        std::string meta = b.author;
        if (!b.sizeText.empty()) {
          if (!meta.empty()) meta += " - ";
          meta += b.sizeText;
        }
        if (!meta.empty()) {
          renderer.drawCenteredText(SMALL_FONT_ID, metaY,
                                    truncateToFit(renderer, SMALL_FONT_ID, meta, W - 2 * SIDE_MARGIN - 20).c_str(),
                                    true);
        }
      }
      renderer.drawCenteredText(SMALL_FONT_ID, hintY, "OK download - Back exit", true);
      break;
    }
    case PHASE_PROFILE: {
      int y = metrics.topPadding + 80;
      if (!profileName.empty()) {
        renderer.drawCenteredText(UI_12_FONT_ID, y,
                                  truncateToFit(renderer, UI_12_FONT_ID, profileName, W - 2 * SIDE_MARGIN - 20).c_str(),
                                  true, EpdFontFamily::BOLD);
        y += 44;
      }
      if (!profileEmail.empty()) {
        renderer.drawCenteredText(UI_10_FONT_ID, y,
                                  truncateToFit(renderer, UI_10_FONT_ID, profileEmail, W - 2 * SIDE_MARGIN - 20)
                                      .c_str(),
                                  true);
        y += 36;
      }
      renderer.drawCenteredText(SMALL_FONT_ID, y, haveSession ? "Signed in" : "Session not cached", true);
      if (!statusMsg.empty()) {
        renderer.drawCenteredText(UI_10_FONT_ID, H - 140,
                                  truncateToFit(renderer, UI_10_FONT_ID, statusMsg, W - 2 * SIDE_MARGIN - 20).c_str(),
                                  true, statusIsError ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      }
      renderer.drawCenteredText(SMALL_FONT_ID, hintY, "Back: return to menu", true);
      break;
    }
    case PHASE_MAIN:
    default: {
      // Compact account line under the title.
      int y = metrics.topPadding + 48;
      if (haveCredentials) {
        std::string acct = baseUrl;
        const size_t scheme = acct.find("://");
        if (scheme != std::string::npos) acct = acct.substr(scheme + 3);
        acct += " - " + email;
        renderer.drawCenteredText(SMALL_FONT_ID, y,
                                  truncateToFit(renderer, SMALL_FONT_ID, acct, W - 2 * SIDE_MARGIN - 20).c_str(),
                                  true);
        y += 24;
      }
      // Menu: Search / Favorites / Profile / Repeat last search.
      std::string lastLabel = "Repeat last search";
      if (!lastQuery.empty()) lastLabel = "Repeat: " + lastQuery;
      const char* menuItems[MENU_ITEMS] = {"Search books", "My favorites", "My downloads", lastLabel.c_str()};
      const int menuTop = y + 16;
      const int maxTextW = W - 2 * SIDE_MARGIN - 24;
      for (int i = 0; i < MENU_ITEMS; i++) {
        const int rowY = menuTop + i * ROW_H;
        const bool sel = (i == menuSel);
        if (sel) renderer.fillRect(SIDE_MARGIN, rowY - 5, W - 2 * SIDE_MARGIN, ROW_H - 7, true);
        const std::string shown = truncateToFit(renderer, UI_10_FONT_ID, menuItems[i], maxTextW);
        renderer.drawText(UI_10_FONT_ID, SIDE_MARGIN + 10, rowY, shown.c_str(), !sel,
                          sel ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      }
      if (!statusMsg.empty()) {
        renderer.drawCenteredText(UI_10_FONT_ID, H - 120,
                                  truncateToFit(renderer, UI_10_FONT_ID, statusMsg, W - 2 * SIDE_MARGIN - 20).c_str(),
                                  true, statusIsError ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      }
      renderer.drawCenteredText(SMALL_FONT_ID, hintY,
                                haveCredentials ? "OK select - Back exit" : "OK set up account - Back exit", true);
      break;
    }
  }

  renderer.displayBuffer();
}