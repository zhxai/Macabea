#include "math/math.h"

#include <chrono>
#include <condition_variable>
#include <list>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>

namespace macabea::math {
namespace {

constexpr size_t CACHE_BYTES = 16u << 20;
constexpr size_t CACHE_ENTRIES = 8192;
constexpr size_t ERROR_COST = 128;
constexpr uint32_t MAX_ABANDONED = 4;
constexpr auto WATCHDOG_INTERVAL = std::chrono::milliseconds(400);
constexpr auto JOB_TIMEOUT = std::chrono::seconds(10);

struct TransparentHash {
  using is_transparent = void;
  size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
};
struct TransparentEq {
  using is_transparent = void;
  bool operator()(std::string_view a, std::string_view b) const { return a == b; }
};

size_t result_cost(const TypesetResult& r) { return r.formula ? r.formula->bytes : ERROR_COST; }

class Lru {
 public:
  Lru(size_t max_bytes, size_t max_entries) : max_bytes_(max_bytes), max_entries_(max_entries) {}

  size_t len() const { return index_.size(); }
  size_t bytes() const { return bytes_; }

  TypesetResult* get(std::string_view key) {
    auto it = index_.find(key);
    if (it == index_.end()) return nullptr;
    list_.splice(list_.begin(), list_, it->second);
    return &it->second->value;
  }
  const TypesetResult* peek(std::string_view key) const {
    auto it = index_.find(key);
    if (it == index_.end()) return nullptr;
    return &it->second->value;
  }
  bool contains(std::string_view key) const { return index_.find(key) != index_.end(); }

  void insert(std::string key, TypesetResult value, size_t cost) {
    if (cost >= max_bytes_) return;
    auto existing = index_.find(key);
    if (existing != index_.end()) erase_entry(existing);
    while ((bytes_ + cost > max_bytes_ || index_.size() >= max_entries_) && !list_.empty()) {
      auto last = std::prev(list_.end());
      bytes_ -= last->cost;
      index_.erase(last->key);
      list_.pop_back();
    }
    list_.push_front(Entry{std::move(key), std::move(value), cost});
    index_.emplace(list_.front().key, list_.begin());
    bytes_ += cost;
  }

  void clear() {
    list_.clear();
    index_.clear();
    bytes_ = 0;
  }

 private:
  struct Entry {
    std::string key;
    TypesetResult value;
    size_t cost;
  };
  using Iter = std::list<Entry>::iterator;
  void erase_entry(std::unordered_map<std::string, Iter, TransparentHash, TransparentEq>::iterator it) {
    bytes_ -= it->second->cost;
    auto list_it = it->second;
    index_.erase(it);
    list_.erase(list_it);
  }

  std::list<Entry> list_;  // front = most recently used
  std::unordered_map<std::string, Iter, TransparentHash, TransparentEq> index_;
  size_t bytes_ = 0;
  size_t max_bytes_;
  size_t max_entries_;
};

struct InFlight {
  uint64_t job = 0;
  std::chrono::steady_clock::time_point start;
};

struct Variant {
  Lru cache{CACHE_BYTES, CACHE_ENTRIES};
  std::unordered_map<std::string, uint64_t> queued;
  std::unordered_map<std::string, InFlight> in_flight;
};

struct QueueKey {
  uint64_t prio = 0;
  bool display = false;
  std::string latex;
  bool operator<(const QueueKey& o) const {
    if (prio != o.prio) return prio < o.prio;
    if (display != o.display) return display < o.display;
    return latex < o.latex;
  }
};

struct State {
  Variant variants[2];
  std::set<QueueKey> queue;
  uint64_t prio = 0;
  uint64_t jobs = 0;
  bool shutting_down = false;
  uint32_t live = 0;
  uint32_t target = 2;
  uint32_t abandoned = 0;
  uint64_t timed_out = 0;
  std::vector<std::thread> threads;
  std::thread watchdog;
  bool watchdog_started = false;
};

Lookup to_lookup(const TypesetResult& r) {
  Lookup l;
  if (r.formula) {
    l.kind = StatusKind::Ready;
    l.formula = r.formula;
  } else {
    l.kind = StatusKind::Failed;
    l.error = std::make_shared<MathErrorInfo>(r.error.value_or(make_error(MathError::Internal)));
  }
  return l;
}

}  // namespace

struct MathEngine::Impl {
  std::mutex mu;
  std::condition_variable cv;
  std::condition_variable watchdog_cv;
  State st;
  std::function<void()> waker;

  explicit Impl(int workers) {
    st.target = static_cast<uint32_t>(workers < 1 ? 1 : workers);
    std::lock_guard<std::mutex> lk(mu);
    for (uint32_t i = 0; i < st.target; ++i) {
      st.live++;
      st.threads.emplace_back([this] { worker_main(); });
    }
    st.watchdog_started = true;
    st.watchdog = std::thread([this] { watchdog_main(); });
  }

  // Requires mu held.
  bool expire_timeouts_locked() {
    auto now = std::chrono::steady_clock::now();
    bool changed = false;
    for (int d = 0; d < 2; ++d) {
      Variant& v = st.variants[d];
      for (auto it = v.in_flight.begin(); it != v.in_flight.end();) {
        if (now - it->second.start > JOB_TIMEOUT) {
          std::string latex = it->first;
          it = v.in_flight.erase(it);
          TypesetResult res;
          res.error = make_error(MathError::Timeout);
          v.cache.insert(std::move(latex), std::move(res), ERROR_COST);
          st.timed_out++;
          changed = true;
        } else {
          ++it;
        }
      }
    }
    if (changed) {
      if (st.live > 0) st.live--;
      if (st.abandoned < MAX_ABANDONED && st.live < st.target) {
        st.abandoned++;
        st.live++;
        st.threads.emplace_back([this] { worker_main(); });
      }
    }
    return changed;
  }

  void worker_main() {
    std::unique_lock<std::mutex> lk(mu);
    for (;;) {
      cv.wait(lk, [this] { return st.shutting_down || !st.queue.empty(); });
      if (st.shutting_down) return;
      auto it = std::prev(st.queue.end());
      QueueKey job = *it;  // std::set elements are const: copy before erasing
      st.queue.erase(it);
      Variant& v = st.variants[job.display ? 1 : 0];
      auto qit = v.queued.find(job.latex);
      if (qit == v.queued.end() || qit->second != job.prio) continue;  // superseded
      v.queued.erase(qit);
      uint64_t jid = ++st.jobs;
      v.in_flight[job.latex] = InFlight{jid, std::chrono::steady_clock::now()};
      lk.unlock();

      TypesetResult res = typeset(job.latex, job.display);

      lk.lock();
      if (st.shutting_down) return;
      auto fit = v.in_flight.find(job.latex);
      if (fit == v.in_flight.end() || fit->second.job != jid) {
        // Timed out and retired by the watchdog: this thread ends.
        return;
      }
      v.in_flight.erase(fit);
      size_t cost = result_cost(res);
      v.cache.insert(job.latex, std::move(res), cost);
      std::function<void()> w;
      if (waker) w = waker;
      lk.unlock();
      if (w) w();
      lk.lock();
    }
  }

  void watchdog_main() {
    std::unique_lock<std::mutex> lk(mu);
    while (!st.shutting_down) {
      watchdog_cv.wait_for(lk, WATCHDOG_INTERVAL);
      if (st.shutting_down) return;
      if (expire_timeouts_locked()) {
        std::function<void()> w;
        if (waker) w = waker;
        if (w) {
          lk.unlock();
          w();
          lk.lock();
        }
      }
    }
  }

  void notify() {
    std::function<void()> w;
    {
      std::lock_guard<std::mutex> lk(mu);
      if (waker) w = waker;
    }
    if (w) w();
  }

  void join_threads() {
    st.shutting_down = true;
    cv.notify_all();
    watchdog_cv.notify_all();
    std::vector<std::thread> to_join;
    {
      std::lock_guard<std::mutex> lk(mu);
      to_join.swap(st.threads);
    }
    for (auto& t : to_join) {
      if (t.joinable()) t.join();
    }
    if (st.watchdog_started && st.watchdog.joinable()) st.watchdog.join();
    st.watchdog_started = false;
  }
};

MathEngine::MathEngine(int workers) : impl_(std::make_unique<Impl>(workers)) {}

MathEngine::~MathEngine() { shutdown(); }

void MathEngine::set_waker(std::function<void()> waker) {
  std::lock_guard<std::mutex> lk(impl_->mu);
  impl_->waker = std::move(waker);
}

void MathEngine::shutdown() {
  if (!impl_) return;
  {
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (impl_->st.shutting_down) return;
  }
  impl_->join_threads();
}

Lookup MathEngine::get(const std::string& latex, bool display) {
  std::unique_lock<std::mutex> lk(impl_->mu);
  bool changed = impl_->expire_timeouts_locked();
  int d = display ? 1 : 0;
  Variant& v = impl_->st.variants[d];
  if (const TypesetResult* r = v.cache.get(latex)) {
    Lookup l = to_lookup(*r);
    if (changed) {
      std::function<void()> w = impl_->waker;
      lk.unlock();
      if (w) w();
    }
    return l;
  }
  if (changed) {
    std::function<void()> w = impl_->waker;
    lk.unlock();
    if (w) w();
    lk.lock();
  }
  if (v.queued.find(latex) != v.queued.end() || v.in_flight.find(latex) != v.in_flight.end()) {
    return Lookup{};
  }
  if (auto err = precheck(latex, display)) {
    TypesetResult r;
    r.error = make_error(*err);
    v.cache.insert(latex, r, ERROR_COST);
    return to_lookup(r);
  }
  uint64_t prio = impl_->st.prio++;
  v.queued[latex] = prio;
  impl_->st.queue.insert(QueueKey{prio, display, latex});
  impl_->cv.notify_one();
  return Lookup{};
}

std::optional<Lookup> MathEngine::peek(const std::string& latex, bool display) {
  std::lock_guard<std::mutex> lk(impl_->mu);
  int d = display ? 1 : 0;
  const TypesetResult* r = impl_->st.variants[d].cache.peek(latex);
  if (!r) return std::nullopt;
  return to_lookup(*r);
}

TypesetResult MathEngine::typeset_blocking(const std::string& latex, bool display) {
  int d = display ? 1 : 0;
  {
    std::lock_guard<std::mutex> lk(impl_->mu);
    if (const TypesetResult* r = impl_->st.variants[d].cache.get(latex)) return *r;
  }
  TypesetResult result = typeset(latex, display);
  std::lock_guard<std::mutex> lk(impl_->mu);
  Variant& v = impl_->st.variants[d];
  if (const TypesetResult* existing = v.cache.get(latex)) return *existing;
  v.cache.insert(latex, result, result_cost(result));
  return result;
}

EngineStats MathEngine::stats() const {
  std::lock_guard<std::mutex> lk(impl_->mu);
  EngineStats s;
  for (int d = 0; d < 2; ++d) {
    const Variant& v = impl_->st.variants[d];
    s.cached += v.cache.len();
    s.bytes += v.cache.bytes();
    s.queued += v.queued.size();
    s.in_flight += v.in_flight.size();
  }
  s.workers = impl_->st.live;
  s.abandoned = impl_->st.abandoned;
  s.timed_out = impl_->st.timed_out;
  return s;
}

void MathEngine::clear_cache() {
  if (!impl_) return;
  std::lock_guard<std::mutex> lk(impl_->mu);
  for (int d = 0; d < 2; ++d) {
    Variant& v = impl_->st.variants[d];
    v.cache.clear();
    v.queued.clear();
  }
  impl_->st.queue.clear();
}

Px formula_px(const Formula& formula, float font_px, float ppp, std::optional<float> max_width_px) {
  float full = font_px * ppp;
  if (full < 0.5f) full = 0.5f;
  float em = full;
  if (max_width_px && *max_width_px > 0.0f && *max_width_px == *max_width_px) {
    float width = formula.width * full;
    if (width > *max_width_px) {
      em = std::max(full * *max_width_px / width, full * MIN_FIT);
    }
  }
  Px px;
  px.width = formula.width * em;
  px.ascent = formula.height * em;
  px.descent = formula.depth * em;
  px.em = em;
  return px;
}

}  // namespace macabea::math
