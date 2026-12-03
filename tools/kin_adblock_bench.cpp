#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <ratio>
#include <sstream>
#include <string>
#include <vector>

#include "kin/adblock_engine.h"

namespace {

using Clock = std::chrono::steady_clock;

std::string ReadAll(const std::string& path) {
  std::ifstream f(path);
  if (!f) return {};
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

}  // namespace

int main(int argc, char** argv) {
  std::string filter_dir = (argc > 1) ? argv[1] : "chromium/filter_lists";
  std::string cache_path = (argc > 2) ? argv[2] : "/tmp/kin_bench_filters.bin";

  const char* kLists[] = {
      "kin_default_filters.txt",
      "easylist.txt",
      "easyprivacy.txt",
      "peter_lowe.txt",
  };

  std::vector<std::string> texts;
  for (const char* name : kLists) {
    std::string p = filter_dir + "/" + name;
    std::string t = ReadAll(p);
    if (!t.empty()) texts.push_back(std::move(t));
  }

  kin::AdblockEngine eng;
  auto t0 = Clock::now();
  for (const auto& t : texts) eng.LoadFilterList(t);
  auto t1 = Clock::now();
  double parse_ms =
      std::chrono::duration<double, std::milli>(t1 - t0).count();

  auto st = eng.stats();

  auto ts0 = Clock::now();
  std::string err;
  bool saved = eng.SaveBinary(cache_path, &err);
  auto ts1 = Clock::now();
  double save_ms =
      std::chrono::duration<double, std::milli>(ts1 - ts0).count();

  if (!saved) {
    std::cerr << "Failed to save binary cache: " << err << "\n";
    return 1;
  }

  std::vector<double> load_runs;
  for (int i = 0; i < 5; ++i) {
    kin::AdblockEngine tmp;
    auto l0 = Clock::now();
    bool ok = tmp.LoadBinary(cache_path, &err);
    auto l1 = Clock::now();
    if (!ok) {
      std::cerr << "Failed to load binary cache: " << err << "\n";
      return 1;
    }
    load_runs.push_back(
        std::chrono::duration<double, std::milli>(l1 - l0).count());
  }
  std::sort(load_runs.begin(), load_runs.end());
  double load_median_ms = load_runs[load_runs.size() / 2];

  // Realistic mixed benchmark corpus (ads, trackers, first-party assets, scripts, images)
  const std::vector<kin::RequestInfo> corpus = {
      {"https://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js", "https://news.example.com/", kin::ResourceType::kScript},
      {"https://www.google-analytics.com/analytics.js", "https://blog.example.org/", kin::ResourceType::kScript},
      {"https://securepubads.g.doubleclick.net/tag/js/gpt.js", "https://news.example.com/", kin::ResourceType::kScript},
      {"https://static.ads-twitter.com/uwt.js", "https://shop.example.net/", kin::ResourceType::kScript},
      {"https://connect.facebook.net/en_US/fbevents.js", "https://shop.example.net/", kin::ResourceType::kScript},
      {"https://cdn.taboola.com/libtrc/impl.2025.js", "https://news.example.com/", kin::ResourceType::kScript},
      {"https://pixel.quantserve.com/pixel/p-test.gif", "https://news.example.com/", kin::ResourceType::kImage},
      {"https://github.githubassets.com/assets/app.js", "https://github.com/Trikooo/kin", kin::ResourceType::kScript},
      {"https://en.wikipedia.org/static/images/icons/wikipedia.png", "https://en.wikipedia.org/wiki/Neovim", kin::ResourceType::kImage},
      {"https://news.ycombinator.com/y18.svg", "https://news.ycombinator.com/", kin::ResourceType::kImage},
      {"https://cdn.jsdelivr.net/npm/htmx.org@2.0.0/dist/htmx.min.js", "https://docs.example.dev/", kin::ResourceType::kScript},
      {"https://fonts.gstatic.com/s/inter/v18/inter.woff2", "https://docs.example.dev/", kin::ResourceType::kFont},
      {"https://api.github.com/repos/Trikooo/kin", "https://github.com/Trikooo/kin", kin::ResourceType::kXmlHttpRequest},
      {"https://cdn.example.com/images/hero-banner.webp", "https://www.example.com/", kin::ResourceType::kImage},
      {"https://analytics.tiktok.com/i18n/pixel/events.js", "https://shop.example.net/", kin::ResourceType::kScript},
      {"https://bat.bing.com/bat.js", "https://shop.example.net/", kin::ResourceType::kScript},
      {"https://www.example.com/static/main.css", "https://www.example.com/", kin::ResourceType::kStylesheet},
      {"https://avatars.githubusercontent.com/u/1?v=4", "https://github.com/", kin::ResourceType::kImage},
      {"https://events.redditmedia.com/v2/pixel", "https://www.reddit.com/", kin::ResourceType::kPing},
      {"https://duckduckgo.com/assets/logo.svg", "https://duckduckgo.com/", kin::ResourceType::kImage},
  };

  // Warmup
  uint64_t warmup_blocked = 0;
  for (int i = 0; i < 1000; ++i) {
    if (eng.ShouldBlock(corpus[i % corpus.size()]).blocked) ++warmup_blocked;
  }

  constexpr int kTotalQueries = 10000;
  std::vector<double> latencies_ns;
  latencies_ns.reserve(kTotalQueries);
  uint64_t blocked_hits = 0;

  auto b0 = Clock::now();
  for (int i = 0; i < kTotalQueries; ++i) {
    const auto& req = corpus[i % corpus.size()];
    auto q0 = Clock::now();
    auto res = eng.ShouldBlock(req);
    auto q1 = Clock::now();
    if (res.blocked) ++blocked_hits;
    latencies_ns.push_back(
        std::chrono::duration<double, std::nano>(q1 - q0).count());
  }
  auto b1 = Clock::now();
  double total_ns = std::chrono::duration<double, std::nano>(b1 - b0).count();
  double mean_ns = total_ns / kTotalQueries;

  std::sort(latencies_ns.begin(), latencies_ns.end());
  double p50 = latencies_ns[kTotalQueries * 50 / 100];
  double p95 = latencies_ns[kTotalQueries * 95 / 100];
  double p99 = latencies_ns[kTotalQueries * 99 / 100];

  auto c0 = Clock::now();
  std::string css = eng.BuildCosmeticStylesheet("www.youtube.com");
  auto c1 = Clock::now();
  double cosmetic_us =
      std::chrono::duration<double, std::micro>(c1 - c0).count();

  std::cout << std::fixed << std::setprecision(2);
  std::cout << "network_block_rules=" << st.network_block_rules << "\n";
  std::cout << "network_exception_rules=" << st.network_exception_rules << "\n";
  std::cout << "cosmetic_rules=" << st.cosmetic_rules << "\n";
  std::cout << "cosmetic_exception_rules=" << st.cosmetic_exception_rules << "\n";
  std::cout << "text_parse_ms=" << parse_ms << "\n";
  std::cout << "binary_save_ms=" << save_ms << "\n";
  std::cout << "binary_load_median_ms=" << load_median_ms << "\n";
  std::cout << "binary_cache_bytes="
            << std::filesystem::file_size(cache_path) << "\n";
  std::cout << "lookup_queries=" << kTotalQueries << "\n";
  std::cout << "lookup_blocked_hits=" << blocked_hits << " (warmup=" << warmup_blocked << ")\n";
  std::cout << "lookup_mean_ns=" << mean_ns << "\n";
  std::cout << "lookup_p50_ns=" << p50 << "\n";
  std::cout << "lookup_p95_ns=" << p95 << "\n";
  std::cout << "lookup_p99_ns=" << p99 << "\n";
  std::cout << "cosmetic_css_us=" << cosmetic_us << " bytes=" << css.size() << "\n";
  return 0;
}
