#pragma once

#include <ArduinoJson.h>
#include <WString.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

namespace freeink {
class SecureHttpClient;
}

// Z-Library: search, browse favorites and download EPUBs directly on the
// reader.
//
// Main menu: Search books / My favorites (/eapi/user/book/saved) / My profile
// (/eapi/user/profile). Favorites list and download exactly like search
// results.
//
// Credentials live in /.crosspoint/plugins/zlibrary/credentials.json
// ({"baseUrl","email","password"}) - the same file the browser plugin uses;
// this activity creates it on first launch when missing. The login session
// (userId/userKey) is cached in /.crosspoint/zlibrary-session.json so most
// visits go straight ahead; a rejected session triggers one re-login.
//
// Transport: pluginhttp::request (SecureHttpClient/TLS) with a DiamWall
// retry - some mirrors answer the first request with a 3xx plus a
// __diamwall cookie, and replaying the request with that cookie passes.
// EPUB files download via HttpDownloader::downloadToFile (progress, cancel,
// .part staging), the same path the OPDS catalog uses.
//
// Crash safety follows WeatherActivity: WiFi is auto-connected before any
// fetch, and at most one blocking request runs per loop() iteration.
class ZLibraryActivity final : public Activity {
 public:
  // Defined out-of-line: the unique_ptr<SecureHttpClient> member needs the
  // complete type, which only this header's includers in the activity cpp
  // have (AppsHubActivity only sees the forward declaration).
  ZLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~ZLibraryActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;

 private:
  struct Book {
    std::string id;
    std::string hash;
    std::string title;
    std::string author;
    std::string sizeText;
  };

  enum Phase { PHASE_MAIN, PHASE_WIFI, PHASE_WORK, PHASE_RESULTS, PHASE_DOWNLOAD, PHASE_PROFILE };
  enum Task {
    TASK_NONE,
    TASK_LOGIN,
    TASK_SEARCH,
    TASK_FAVORITES,
    TASK_DOWNLOADS,  // download history (/eapi/user/book/downloaded)
    TASK_DL_LINK,
    TASK_DOWNLOAD,
    TASK_PROFILE  // dormant: menu links My downloads instead (user request)
  };

  Phase phase = PHASE_MAIN;
  Task workTask = TASK_NONE;  // task queued (or running) in PHASE_WORK/PHASE_DOWNLOAD
  bool workQueued = false;    // run workTask on the next loop pass
  Task followUpTask = TASK_NONE;  // task to run after a successful login
  Task wifiResumeTask = TASK_NONE;
  // WiFi auto-connect: started at app launch (menu stays interactive) and/or
  // by startWork; the loop() watcher resolves it into a resume task or error.
  bool wifiConnecting = false;
  unsigned long wifiDeadlineMs = 0;
  bool loginRetried = false;  // one re-login per search round

  // One TLS session reused across login/search/link requests (repeated
  // handshakes permanently fragment the heap - see PluginHttp.h).
  std::unique_ptr<freeink::SecureHttpClient> httpSession;

  // Credentials (persisted in the plugin's credentials.json)
  std::string baseUrl;
  std::string email;
  std::string password;
  bool haveCredentials = false;

  // Session (persisted in /.crosspoint/zlibrary-session.json)
  std::string sessionUserId;
  std::string sessionUserKey;
  bool haveSession = false;

  // Main menu (Search / Favorites / Profile / Repeat last search)
  int menuSel = 0;
  std::string lastQuery;  // persisted for one-tap repeat

  // List state (search results, favorites, or download history)
  std::string pendingQuery;  // query awaiting login + search
  std::vector<Book> books;
  bool resultsAreFavorites = false;
  bool resultsAreDownloads = false;
  int pageIndex = 1;
  int selection = 0;     // row index in the results list
  int scrollOffset = 0;  // first visible row
  bool hasPrevPage = false;
  bool hasNextPage = false;
  int pendingBookIndex = -1;  // book selected for download

  // Profile (fetched, shown once)
  std::string profileName;
  std::string profileEmail;

  // Download state
  std::string downloadUrl;
  std::string downloadDest;
  size_t downloadProgress = 0;
  size_t downloadTotal = 0;
  int lastRenderedPercent = -1;
  unsigned long lastProgressUpdateMs = 0;
  bool cancelDownload = false;

  std::string statusMsg;
  bool statusIsError = false;
  ButtonNavigator buttonNavigator;

  void loadCredentials();
  void saveCredentials();
  void loadSession();
  void saveSession();
  void clearSession();
  void loadLastQuery();
  void saveLastQuery();
  void setStatus(const std::string& msg, bool isError = false);
  void startWifiAutoConnect(Task resumeTask);
  void startWork(Task task);
  void beginWork(Task task);
  bool runTask();
  static bool tlsRoom();
  int apiCall(const std::string& method, const std::string& url, const std::string& body,
              const std::vector<std::pair<std::string, std::string>>& headers, String& out,
              std::vector<std::pair<std::string, std::string>>* respHeaders = nullptr);
  bool extractSession(JsonDocument& doc, const std::vector<std::pair<std::string, std::string>>& respHeaders);
  bool login();
  // Returns SEARCH_OK / SEARCH_RELOGIN / SEARCH_FAIL (status set on failure).
  int searchPage(int page);
  // Favorites (/eapi/user/book/saved) - same list + download path as search.
  int fetchSavedBooks(int page);
  // Download history (/eapi/user/book/downloaded).
  int fetchDownloadedBooks(int page);
  // PROFILE_OK / PROFILE_RELOGIN / PROFILE_FAIL.
  int fetchProfile();
  // Shared response parsing for search + favorites; fills books + paging.
  int parseBooksResponse(int status, const String& out);
  // Session-aware task start: logs in first when no session is cached.
  void startBooksTask(Task task);
  bool fetchDownloadLink(const Book& book);
  bool downloadBook(const Book& book);
  void onDownloadProgress(size_t downloaded, size_t total);
  void promptQuery();
  void promptCredentials();
  void promptCredentialsStep(int step);
  void openSelected();
  void moveSelection(int delta);
  int rowCount() const;
  int rowBookIndex(int row) const;

  static std::string urlEncodeForm(const std::string& value);
  static std::string safeFilePart(const std::string& value);
  static std::string formatBytes(size_t bytes);
};