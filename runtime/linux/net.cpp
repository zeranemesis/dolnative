// The requests of achievements.cpp on Linux, through libcurl, looked for when the first one is made.
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

namespace {
struct Curl {
  int (*global)(long);
  void* (*init)();
  int (*setopt)(void*, int, ...);
  int (*perform)(void*);
  int (*getinfo)(void*, int, ...);
  void (*cleanup)(void*);
  void* (*append)(void*, const char*);
  void (*free_all)(void*);
  bool ok = false;
};
const Curl& curl() {
  static Curl c;
  static std::once_flag once;
  std::call_once(once, [] {
    void* lib = nullptr;
    for (const char* name : {"libcurl.so.4", "libcurl-gnutls.so.4"}) if ((lib = dlopen(name, RTLD_NOW))) break;
    if (!lib) { std::fprintf(stderr, "dolnative: libcurl is missing: no achievements\n"); return; }
    const auto find = [&](auto& f, const char* name) { return (f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name))) != nullptr; };
    c.ok = find(c.global, "curl_global_init") && find(c.init, "curl_easy_init") && find(c.setopt, "curl_easy_setopt") &&
           find(c.perform, "curl_easy_perform") && find(c.getinfo, "curl_easy_getinfo") && find(c.cleanup, "curl_easy_cleanup") &&
           find(c.append, "curl_slist_append") && find(c.free_all, "curl_slist_free_all") && !c.global(3);
  });
  return c;
}
size_t take(char* data, size_t one, size_t n, void* to) { static_cast<std::string*>(to)->append(data, one * n); return one * n; }
} // namespace

// the status of the answer, 0 when there is none
int linux_http(const std::string& agent, const std::string& url, const std::string& post, const std::string& type, std::string& body) {
  const Curl& c = curl();
  void* h = c.ok ? c.init() : nullptr;
  if (!h) return 0;
  c.setopt(h, 10002, url.c_str());
  c.setopt(h, 10018, agent.c_str());
  c.setopt(h, 99, 1l);     // no signals: threads are used
  c.setopt(h, 181, 3l);    // http and https, and https only where the server sends to
  c.setopt(h, 182, 2l);
  c.setopt(h, 52, 1l);
  c.setopt(h, 68, 10l);
  c.setopt(h, 78, 15l);    // seconds: to connect, then without a byte
  c.setopt(h, 19, 1l);
  c.setopt(h, 20, 30l);
  if (const char* other = std::getenv("CURL_CA_BUNDLE")) c.setopt(h, 10065, other);
  void* headers = nullptr;
  if (!post.empty()) {
    headers = c.append(nullptr, ("Content-Type: " + (type.empty() ? std::string("application/x-www-form-urlencoded") : type)).c_str());
    c.setopt(h, 10023, headers);
    c.setopt(h, 60, long(post.size()));
    c.setopt(h, 10015, post.c_str());
  }
  c.setopt(h, 20011, take);
  c.setopt(h, 10001, &body);
  const int result = c.perform(h);
  long status = 0;
  c.getinfo(h, 0x200002, &status);
  c.cleanup(h);
  if (headers) c.free_all(headers);
  return result ? 0 : int(status);
}
