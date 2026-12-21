#pragma once

#include <js/CallAndConstruct.h>
#include <js/GlobalObject.h>
#include <js/Promise.h>
#include <js-config.h>
#include <algorithm>
#include <chrono>
#include <list>
#include <mutex>

// SpiderMonkey ESR predating MicroTask.h delegates individual Promise jobs to
// the embedding. Keep them rooted until the owning script thread runs them.
class LegacyJsJobs final : public JS::JobQueue {
  using Jobs = std::list<JS::PersistentRootedObject>;
  using Clock = std::chrono::steady_clock;
#if MOZJS_MAJOR_VERSION >= 140
  using DispatchTask = js::UniquePtr<JS::Dispatchable>;
#else
  using DispatchTask = JS::Dispatchable *;
#endif

  struct ScheduledDispatch {
    DispatchTask task;
    Clock::time_point ready;
  };

  class Saved final : public SavedJobQueue {
  public:
    explicit Saved(Jobs &active) : active_(active) { jobs_.splice(jobs_.end(), active_); }
    ~Saved() override { active_.splice(active_.begin(), jobs_); }

  private:
    Jobs &active_;
    Jobs jobs_;
  };

public:
  void install(JSContext *cx) {
    JS_SetContextPrivate(cx, this);
    JS::SetJobQueue(cx, this);
#if MOZJS_MAJOR_VERSION >= 140
    JS::InitDispatchsToEventLoop(cx, dispatch, delayed_dispatch, this);
#else
    JS::InitDispatchToEventLoop(cx, dispatch, this);
#endif
  }

  void shutdown(JSContext *cx) {
    std::list<ScheduledDispatch> pending;
    {
      std::lock_guard lock(mutex_);
      closing_ = true;
      pending.splice(pending.end(), dispatches_);
    }
    for (auto &entry : pending)
      run_task(cx, std::move(entry.task), JS::Dispatchable::ShuttingDown);
    JS::ShutdownAsyncTasks(cx);
    jobs_.clear();
  }

  void run_dispatch(JSContext *cx) {
    DispatchTask task;
    {
      std::lock_guard lock(mutex_);
      if (dispatches_.empty())
        return;
      const auto now = Clock::now();
      auto ready = std::find_if(dispatches_.begin(), dispatches_.end(),
                                [now](const auto &entry) { return entry.ready <= now; });
      if (ready == dispatches_.end())
        return;
      task = std::move(ready->task);
      dispatches_.erase(ready);
    }
    run_task(cx, std::move(task), JS::Dispatchable::NotShuttingDown);
  }

  bool dequeue(JS::MutableHandleObject job) {
    if (jobs_.empty())
      return false;
    job.set(jobs_.front());
    jobs_.pop_front();
    return true;
  }

  static bool run(JSContext *cx, JS::HandleObject job) {
    JS::RootedValue result(cx);
    return JS::Call(cx, JS::UndefinedHandleValue, job, JS::HandleValueArray::empty(), &result);
  }

private:
#if MOZJS_MAJOR_VERSION >= 140
  bool getHostDefinedData(JSContext *, JS::MutableHandleObject data) const override {
    data.set(nullptr);
    return true;
  }

#else
  JSObject *getIncumbentGlobal(JSContext *cx) override {
    return JS::CurrentGlobalOrNull(cx);
  }
#endif
#if MOZJS_MAJOR_VERSION >= 128
  bool isDrainingStopped() const override { return false; }
#endif

  bool enqueuePromiseJob(JSContext *cx, JS::HandleObject, JS::HandleObject job,
                         JS::HandleObject, JS::HandleObject) override {
    try {
      jobs_.emplace_back(cx, job);
      return true;
    } catch (const std::bad_alloc &) {
      JS_ReportOutOfMemory(cx);
      return false;
    }
  }

  void runJobs(JSContext *cx) override {
    // This entry point serves SpiderMonkey's debugger queue interruption.
    JS::RootedObject job(cx);
    while (dequeue(&job)) {
      JSAutoRealm realm(cx, job);
      if (!run(cx, job))
        js_report_exception(cx);
    }
  }

  bool empty() const override { return jobs_.empty(); }

  js::UniquePtr<SavedJobQueue> saveJobQueue(JSContext *cx) override {
    auto queue = js::MakeUnique<Saved>(jobs_);
    if (!queue)
      JS_ReportOutOfMemory(cx);
    return queue;
  }

  bool enqueue_dispatch(DispatchTask &task, Clock::time_point ready) {
    std::lock_guard lock(mutex_);
    if (!closing_) {
      try {
        dispatches_.emplace_back(std::move(task), ready);
        return true;
      } catch (const std::bad_alloc &) {
        closing_ = true;
      }
    }
    return false;
  }

#if MOZJS_MAJOR_VERSION >= 140
  static bool delayed_dispatch(void *closure, DispatchTask &&task, uint32_t delay) {
    auto &queue = *static_cast<LegacyJsJobs *>(closure);
    if (queue.enqueue_dispatch(task, Clock::now() + std::chrono::milliseconds(delay)))
      return true;
    JS::Dispatchable::ReleaseFailedTask(std::move(task));
    return false;
  }

  static bool dispatch(void *closure, DispatchTask &&task) {
    return delayed_dispatch(closure, std::move(task), 0);
  }

  static void run_task(JSContext *cx, DispatchTask &&task, JS::Dispatchable::MaybeShuttingDown state) {
    JS::Dispatchable::Run(cx, std::move(task), state);
  }
#else
  static bool dispatch(void *closure, DispatchTask task) {
    return static_cast<LegacyJsJobs *>(closure)->enqueue_dispatch(task, {});
  }

  static void run_task(JSContext *cx, DispatchTask task, JS::Dispatchable::MaybeShuttingDown state) {
    task->run(cx, state);
  }
#endif

  Jobs jobs_;
  std::mutex mutex_;
  std::list<ScheduledDispatch> dispatches_;
  bool closing_ = false;
};
