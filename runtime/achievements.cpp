// RetroAchievements through rcheevos' rc_client: the disc identified by its hash, the achievements checked
// on the game's memory once per image, unlocks and leaderboards sent to retroachievements.org, popups and a
// page in the in-game menu (F1). The account is entered there by the player; only the session token is kept,
// in %LOCALAPPDATA%\dolnative\retroachievements.ini.
//   DOLN_RA=0 turns it off; DOLN_RA_HARDCORE=1 asks for hardcore mode.
// The server calls run on a thread of their own (WinHTTP); their answers are handed to rc_client on the game's
// thread, where the per-image work runs.
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif
#include <imgui.h>
#include <rc_client.h>
#include <rc_consoles.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include <string>
#include <thread>
#include <vector>
#include "texts.hpp"
using texts::T;

extern "C" uint8_t* ppc_mem;

static rc_client_t* g_client;
static bool g_hardcore, g_logging_in, g_loading;
extern "C" int ra_is_hardcore(void) { return g_client && g_hardcore; }
static bool g_ask_login;
static std::string g_error, g_user_agent;
static char g_name[128], g_password[128]; // the login form; the password is wiped once sent

// ---- settings: the session token, never the password
static std::string ini_path() {
  const char* base = std::getenv("LOCALAPPDATA");
  return base ? std::string(base) + "/dolnative/retroachievements.ini" : std::string();
}
static void save_login(const char* user, const char* token) {
  if (FILE* f = std::fopen(ini_path().c_str(), "w")) {
#ifndef _WIN32
    fchmod(fileno(f), 0600); // the other users of this computer have no business in it, as in Windows' folder
#endif
    if (user && token) std::fprintf(f, "user=%s\ntoken=%s\n", user, token);
    std::fclose(f);
  }
}
static bool load_login(std::string& user, std::string& token) {
  FILE* f = std::fopen(ini_path().c_str(), "r");
  if (!f) return false;
  char line[512];
  while (std::fgets(line, sizeof line, f)) {
    line[std::strcspn(line, "\r\n")] = 0;
    if (!std::strncmp(line, "user=", 5)) user = line + 5;
    if (!std::strncmp(line, "token=", 6)) token = line + 6;
  }
  std::fclose(f);
  return !user.empty() && !token.empty();
}

// ---- popups: a few seconds each, in the lower right corner
struct Popup { std::string title, text; double until; };
static std::deque<Popup> g_popups;
void popup(std::string title, std::string text) {
  g_popups.push_back({std::move(title), std::move(text), ImGui::GetTime() + 5.0});
  if (g_popups.size() > 4) g_popups.pop_front();
}

// ---- the server: requests on threads, answers queued for the game's thread
struct Answer { rc_client_server_callback_t callback; void* data; std::string body; int status; };
static std::mutex g_lock;
static std::vector<Answer> g_answers;

#ifndef _WIN32
#define SecureZeroMemory explicit_bzero
int linux_http(const std::string& agent, const std::string& url, const std::string& post, const std::string& type, std::string& body); // linux/net.cpp
static int http(const std::string& url, const std::string& post, const std::string& type, std::string& body) {
  const int status = linux_http(g_user_agent, url, post, type, body);
  return status ? status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
}
#else
static std::wstring widen(const std::string& s) {
  std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], int(w.size()));
  return w;
}
// one HTTP request; the body and the status (RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR when it failed)
static int http(const std::string& url, const std::string& post, const std::string& type, std::string& body) {
  const std::wstring wurl = widen(url);
  URL_COMPONENTS parts{};
  parts.dwStructSize = sizeof parts;
  wchar_t host[256], path[4096];
  parts.lpszHostName = host, parts.dwHostNameLength = 256, parts.lpszUrlPath = path, parts.dwUrlPathLength = 4096;
  wchar_t extra[4096];
  parts.lpszExtraInfo = extra, parts.dwExtraInfoLength = 4096;
  if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &parts)) return RC_API_SERVER_RESPONSE_CLIENT_ERROR;
  int status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
  HINTERNET session = WinHttpOpen(widen(g_user_agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
  HINTERNET connect = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
  const std::wstring object = std::wstring(path) + extra;
  HINTERNET request = connect ? WinHttpOpenRequest(connect, post.empty() ? L"GET" : L"POST", object.c_str(), nullptr,
                                                   WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                   parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                              : nullptr;
  const std::wstring header = L"Content-Type: " + widen(type.empty() ? "application/x-www-form-urlencoded" : type);
  if (request && WinHttpSendRequest(request, post.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : header.c_str(), DWORD(-1),
                                    post.empty() ? nullptr : (void*)post.data(), DWORD(post.size()), DWORD(post.size()), 0) &&
      WinHttpReceiveResponse(request, nullptr)) {
    DWORD code = 0, size = sizeof code;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &size, nullptr);
    status = int(code);
    for (DWORD n = 0; WinHttpQueryDataAvailable(request, &n) && n;) {
      std::string chunk(n, '\0');
      DWORD read = 0;
      if (!WinHttpReadData(request, &chunk[0], n, &read) || !read) break;
      body.append(chunk.data(), read);
    }
  }
  if (request) WinHttpCloseHandle(request);
  if (connect) WinHttpCloseHandle(connect);
  if (session) WinHttpCloseHandle(session);
  return status;
}
#endif
static void RC_CCONV server_call(const rc_api_request_t* r, rc_client_server_callback_t callback, void* data, rc_client_t*) {
  std::string url = r->url, post = r->post_data ? r->post_data : "", type = r->content_type ? r->content_type : "";
  std::thread([url, post, type, callback, data] {
    std::string body;
    const int status = http(url, post, type, body);
    std::lock_guard<std::mutex> hold(g_lock);
    g_answers.push_back({callback, data, std::move(body), status});
  }).detach();
}
static void deliver_answers() {
  std::vector<Answer> ready;
  {
    std::lock_guard<std::mutex> hold(g_lock);
    ready.swap(g_answers);
  }
  for (Answer& a : ready) {
    const rc_api_server_response_t response{a.body.data(), a.body.size(), a.status};
    a.callback(&response, a.data);
  }
}

// ---- the game's memory: the console's 24 MiB as RetroAchievements numbers them (0 = 0x80000000)
static uint32_t RC_CCONV read_memory(uint32_t address, uint8_t* buffer, uint32_t n, rc_client_t*) {
  if (address >= 0x01800000u) return 0;
  if (n > 0x01800000u - address) n = 0x01800000u - address;
  std::memcpy(buffer, ppc_mem + address, n);
  return n;
}

static void on_indicator(const rc_client_event_t* e);
static void RC_CCONV on_event(const rc_client_event_t* e, rc_client_t*) {
  switch (e->type) {
  case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
    popup(T("Succès débloqué ({0} pts)", e->achievement->points), std::string(e->achievement->title) + " — " +
          e->achievement->description);
    break;
  case RC_CLIENT_EVENT_GAME_COMPLETED: popup(T("Jeu terminé à 100 %"), T("Tous les succès sont débloqués.")); break;
  case RC_CLIENT_EVENT_LEADERBOARD_STARTED: popup(T("Classement commencé"), e->leaderboard->title); break;
  case RC_CLIENT_EVENT_LEADERBOARD_FAILED: popup(T("Classement manqué"), e->leaderboard->title); break;
  case RC_CLIENT_EVENT_LEADERBOARD_SUBMITTED:
    popup(T("Classement envoyé"), T("{0} : {1}", e->leaderboard->title, e->leaderboard->tracker_value));
    break;
  case RC_CLIENT_EVENT_SERVER_ERROR: popup(T("RetroAchievements : erreur du serveur"), e->server_error->error_message); break;
  case RC_CLIENT_EVENT_DISCONNECTED: popup("RetroAchievements", T("Hors ligne : les succès seront envoyés plus tard.")); break;
  case RC_CLIENT_EVENT_RECONNECTED: popup("RetroAchievements", T("Reconnecté : les succès en attente sont envoyés.")); break;
  default: on_indicator(e); break;
  }
}

// ---- what stays on screen: challenges under way, progress, leaderboard timers
static std::map<uint32_t, std::string> g_challenges, g_trackers;
static std::string g_progress;
static void on_indicator(const rc_client_event_t* e) {
  switch (e->type) {
  case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW: g_challenges[e->achievement->id] = e->achievement->title; break;
  case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_HIDE: g_challenges.erase(e->achievement->id); break;
  case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
  case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
    g_progress = T("{0} : {1}", e->achievement->title, e->achievement->measured_progress);
    break;
  case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_HIDE: g_progress.clear(); break;
  case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_SHOW:
  case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_UPDATE:
    g_trackers[e->leaderboard_tracker->id] = e->leaderboard_tracker->display;
    break;
  case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_HIDE: g_trackers.erase(e->leaderboard_tracker->id); break;
  default: break;
  }
}

static std::string g_disc;
static void load_game();
static void RC_CCONV game_loaded(int result, const char* error, rc_client_t* client, void*) {
  g_loading = false;
  if (result != RC_OK) {
    g_error = result == RC_NO_GAME_LOADED ? T("ce disque n'est pas reconnu par retroachievements.org")
              : error ? error : T("jeu non chargé");
    popup("RetroAchievements", g_error);
    std::fprintf(stderr, "dolnative: RetroAchievements: %s\n", g_error.c_str());
    return;
  }
  const rc_client_game_t* game = rc_client_get_game_info(client);
  rc_client_user_game_summary_t s{};
  rc_client_get_user_game_summary(client, &s);
  std::fprintf(stderr, "dolnative: RetroAchievements: %s, %u/%u achievements\n", game ? game->title : "?",
               s.num_unlocked_achievements, s.num_core_achievements);
  popup(game ? game->title : "RetroAchievements", T("{0} succès sur {1}", s.num_unlocked_achievements, s.num_core_achievements) +
        (rc_client_get_hardcore_enabled(client) ? " (hardcore)" : ""));
}
static void load_game() {
  if (g_disc.empty() || g_loading || rc_client_is_game_loaded(g_client)) return;
  g_loading = true;
  rc_client_begin_identify_and_load_game(g_client, RC_CONSOLE_GAMECUBE, g_disc.c_str(), nullptr, 0, game_loaded, nullptr);
}
static void RC_CCONV logged_in(int result, const char* error, rc_client_t* client, void*) {
  g_logging_in = false;
  if (result != RC_OK) {
    g_error = error ? error : T("connexion refusée");
    popup("RetroAchievements", g_error);
    if (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN) save_login(nullptr, nullptr);
    return;
  }
  g_error.clear();
  const rc_client_user_t* user = rc_client_get_user_info(client);
  if (user) save_login(user->username, user->token);
  load_game();
}

extern "C" void ra_start(const char* disc_path) {
  const char* on = std::getenv("DOLN_RA");
  if (on && !std::strcmp(on, "0")) return;
  g_client = rc_client_create(read_memory, server_call);
  if (!g_client) return;
  char clause[64] = "";
  rc_client_get_user_agent_clause(g_client, clause, sizeof clause);
  g_user_agent = std::string("dolnative/0.1 ") + clause;
  rc_client_set_event_handler(g_client, on_event);
  const char* hc = std::getenv("DOLN_RA_HARDCORE");
  g_hardcore = hc && std::atoi(hc);
  rc_client_set_hardcore_enabled(g_client, g_hardcore);
  g_disc = disc_path ? disc_path : "";
  if (const char* host = std::getenv("DOLN_RA_HOST")) rc_client_set_host(g_client, host); // for tests
  std::string user, token;
  if (load_login(user, token)) {
    g_logging_in = true;
    rc_client_begin_login_with_token(g_client, user.c_str(), token.c_str(), logged_in, nullptr);
  } else {
    g_ask_login = true; // ImGui is not there yet
  }
}

// at each image the game shows; ra_idle while it is paused (the answers still arrive). The site's conditions count
// the console's retraces, so a game at 30 images per second counts for two each time
extern "C" void ra_frame(uint32_t retraces) {
  if (!g_client) return;
  deliver_answers();
  for (uint32_t i = 0; i < std::min(retraces, 60u); ++i) rc_client_do_frame(g_client);
}
extern "C" void ra_idle(void) {
  if (!g_client) return;
  deliver_answers();
  rc_client_idle(g_client);
}

// popups, over the game (overlay_draw)
extern "C" void ra_draw_popups(void) {
  if (g_ask_login) {
    g_ask_login = false;
    popup("RetroAchievements", T("F1 / Select + Start pour vous connecter à votre compte."));
  }
  const double now = ImGui::GetTime();
  while (!g_popups.empty() && g_popups.front().until < now) g_popups.pop_front();
  const ImGuiIO& io = ImGui::GetIO();
  float y = io.DisplaySize.y - 12;
  for (size_t i = g_popups.size(); i-- > 0;) {
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12, y), ImGuiCond_Always, ImVec2(1, 1));
    ImGui::SetNextWindowBgAlpha(0.85f);
    char id[32];
    std::snprintf(id, sizeof id, "##ra%zu", i);
    ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::TextColored(ImVec4(1.f, 0.85f, 0.3f, 1), "%s", g_popups[i].title.c_str());
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24);
    ImGui::TextUnformatted(g_popups[i].text.c_str());
    ImGui::PopTextWrapPos();
    y -= ImGui::GetWindowHeight() + 8;
    ImGui::End();
  }
  if (g_challenges.empty() && g_trackers.empty() && g_progress.empty()) return;
  ImGui::SetNextWindowPos(ImVec2(12, io.DisplaySize.y - 12), ImGuiCond_Always, ImVec2(0, 1));
  ImGui::SetNextWindowBgAlpha(0.6f);
  ImGui::Begin("##ra_now", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
               ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
  for (const auto& t : g_trackers) ImGui::TextUnformatted(t.second.c_str());
  for (const auto& c : g_challenges) ImGui::TextUnformatted(T("Défi : {0}", c.second).c_str());
  if (!g_progress.empty()) ImGui::TextUnformatted(g_progress.c_str());
  ImGui::End();
}

static const char* bucket_name(const rc_client_achievement_bucket_t& b) {
  switch (b.bucket_type) {
  case RC_CLIENT_ACHIEVEMENT_BUCKET_LOCKED: return "Verrouillés";
  case RC_CLIENT_ACHIEVEMENT_BUCKET_UNLOCKED: return "Débloqués";
  case RC_CLIENT_ACHIEVEMENT_BUCKET_UNSUPPORTED: return "Non pris en charge";
  case RC_CLIENT_ACHIEVEMENT_BUCKET_RECENTLY_UNLOCKED: return "Débloqués récemment";
  case RC_CLIENT_ACHIEVEMENT_BUCKET_ACTIVE_CHALLENGE: return "Défis en cours";
  case RC_CLIENT_ACHIEVEMENT_BUCKET_ALMOST_THERE: return "Presque débloqués";
  case RC_CLIENT_ACHIEVEMENT_BUCKET_UNSYNCED: return "Pas encore envoyés";
  default: return b.label;
  }
}

// the RetroAchievements part of the in-game menu
// the achievements won and to win, for the in-game menu's first page; 0: no account or none for this game
extern "C" int ra_progress(int* won, int* all) {
  if (!g_client || !rc_client_is_game_loaded(g_client)) return 0;
  rc_client_user_game_summary_t s{};
  rc_client_get_user_game_summary(g_client, &s);
  *won = int(s.num_unlocked_achievements), *all = int(s.num_core_achievements);
  return *all > 0;
}

extern "C" void ra_draw_menu(void (*save_setting)(const char*, const char*)) {
  if (!g_client) {
    ImGui::TextDisabled("%s", T("Désactivés (DOLN_RA=0).").c_str());
    return;
  }
  const rc_client_user_t* user = rc_client_get_user_info(g_client);
  if (!user) {
    ImGui::TextWrapped("%s", T("Connectez-vous avec votre compte retroachievements.org.").c_str());
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13);
    ImGui::InputText(T("Identifiant").c_str(), g_name, sizeof g_name);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13);
    ImGui::InputText(T("Mot de passe").c_str(), g_password, sizeof g_password, ImGuiInputTextFlags_Password);
    ImGui::BeginDisabled(g_logging_in || !g_name[0] || !g_password[0]);
    if (ImGui::Button(T(g_logging_in ? "Connexion…" : "Se connecter").c_str())) {
      g_logging_in = true;
      g_error.clear();
      rc_client_begin_login_with_password(g_client, g_name, g_password, logged_in, nullptr);
      SecureZeroMemory(g_password, sizeof g_password);
    }
    ImGui::EndDisabled();
    if (!g_error.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.45f, 1), "%s", g_error.c_str());
    return;
  }
  ImGui::TextUnformatted(T("Connecté : {0} ({1} points)", user->display_name, g_hardcore ? user->score : user->score_softcore).c_str());
  ImGui::SameLine();
  if (ImGui::SmallButton(T("Se déconnecter").c_str())) {
    rc_client_logout(g_client);
    save_login(nullptr, nullptr);
    return;
  }
  bool hardcore = rc_client_get_hardcore_enabled(g_client) != 0;
  if (ImGui::Checkbox(T("Mode hardcore").c_str(), &hardcore)) {
    if (hardcore) popup(T("Mode hardcore"), T("Au prochain lancement du jeu.")); // turned on now, it would want a reset
    else rc_client_set_hardcore_enabled(g_client, 0), g_hardcore = false;
    save_setting("ra_hardcore", hardcore ? "1" : "0");
  }
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("%s", T("Les succès comptent double sur le site. dolnative n'étant pas un émulateur reconnu par\n"
                                    "RetroAchievements, le serveur peut refuser les succès hardcore.").c_str());
  if (!rc_client_is_game_loaded(g_client)) {
    ImGui::TextDisabled("%s", (g_loading ? T("Recherche du jeu…") : g_error.empty() ? T("Aucun jeu chargé.") : g_error).c_str());
    return;
  }
  const rc_client_game_t* game = rc_client_get_game_info(g_client);
  rc_client_user_game_summary_t s{};
  rc_client_get_user_game_summary(g_client, &s);
  ImGui::TextUnformatted(T("{0} : {1}/{2} succès, {3}/{4} points", game->title, s.num_unlocked_achievements,
                           s.num_core_achievements, s.points_unlocked, s.points_core).c_str());
  if (!s.num_core_achievements) return;
  rc_client_achievement_list_t* list = rc_client_create_achievement_list(
      g_client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_PROGRESS);
  ImGui::BeginChild("##achievements", ImVec2(0, 0), ImGuiChildFlags_Borders);
  for (uint32_t b = 0; list && b < list->num_buckets; ++b) {
    const rc_client_achievement_bucket_t& bucket = list->buckets[b];
    ImGui::TextDisabled("%s", T(bucket_name(bucket)).c_str());
    for (uint32_t i = 0; i < bucket.num_achievements; ++i) {
      const rc_client_achievement_t* a = bucket.achievements[i];
      const ImVec4 color = a->unlocked ? ImVec4(0.55f, 0.9f, 0.55f, 1) : ImVec4(1, 1, 1, 1);
      ImGui::TextColored(color, "%s %s (%u)", a->unlocked ? "✓" : "·", a->title, a->points);
      ImGui::PushTextWrapPos(0);
      ImGui::TextDisabled("%s%s%s", a->description, a->measured_progress[0] ? " — " : "", a->measured_progress);
      ImGui::PopTextWrapPos();
    }
  }
  ImGui::EndChild();
  rc_client_destroy_achievement_list(list);
}
