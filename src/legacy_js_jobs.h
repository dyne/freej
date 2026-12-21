#pragma once

#include <js/CallAndConstruct.h>
#include <js/GlobalObject.h>
#include <js/Promise.h>
#include <list>
#include <mutex>

// SpiderMonkey ESR predating MicroTask.h delegates individual Promise jobs to
// the embedding. Keep them rooted until the owning script thread runs them.
class LegacyJsJobs final : public JS::JobQueue {
  using Jobs = std::list<JS::PersistentRootedObject>;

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
    JS::InitDispatchToEventLoop(cx, dispatch, this);
  }

  void shutdown(JSContext *cx) {
    std::list<JS::Dispatchable *> pending;
    {
      std::lock_guard lock(mutex_);
      closing_ = true;
      pending.splice(pending.end(), dispatches_);
    }
    for (auto *task : pending)
      task->run(cx, JS::Dispatchable::ShuttingDown);
    JS::ShutdownAsyncTasks(cx);
    jobs_.clear();
  }

  void run_dispatch(JSContext *cx) {
    JS::Dispatchable *task;
    {
      std::lock_guard lock(mutex_);
      if (dispatches_.empty())
        return;
      task = dispatches_.front();
      dispatches_.pop_front();
    }
    task->run(cx, JS::Dispatchable::NotShuttingDown);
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
  JSObject *getIncumbentGlobal(JSContext *cx) override {
    return JS::CurrentGlobalOrNull(cx);
  }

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

  static bool dispatch(void *closure, JS::Dispatchable *task) {
    auto &queue = *static_cast<LegacyJsJobs *>(closure);
    std::lock_guard lock(queue.mutex_);
    if (queue.closing_)
      return false;
    try {
      queue.dispatches_.push_back(task);
      return true;
    } catch (const std::bad_alloc &) {
      queue.closing_ = true;
      return false;
    }
  }

  Jobs jobs_;
  std::mutex mutex_;
  std::list<JS::Dispatchable *> dispatches_;
  bool closing_ = false;
};
