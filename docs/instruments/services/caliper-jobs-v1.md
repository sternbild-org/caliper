# caliper.jobs.v1

Service id `caliper.jobs.v1` provides background compute with progress and cancel.

## Types

<!-- c-api types sdk/instrument/include/caliper/services/jobs_v1.h CaliperJobControl CaliperJobFn level=3 -->

## Calls

<!-- c-api calls sdk/instrument/include/caliper/services/jobs_v1.h CaliperJobsV1 -->

## Ids

<!-- c-api ids sdk/instrument/include/caliper/services/jobs_v1.h -->

## Semantics

**Threading.** Job functions do not run on the frame thread. You call `submit(label, fn, user)` from `on_frame` or from any other place, and Caliper App runs `fn` on a **host worker thread**. Your frame stays fluid while the work runs. Job functions are **trusted code**. The app runs each one under its crash guard, the same best-effort containment it uses for `frame()` (see [Trust Model](../trust-model.md)). The guard is not a sandbox, and a custom host or the fixture host with a test table can run jobs without a guard. Keep job code disciplined.

**A job that faults or throws fails.** Under Caliper App, a signal (`SIGSEGV`, `SIGBUS`, `SIGFPE`, or `SIGILL`, which includes a stack overflow) ends only that job. A C++ exception that escapes `fn` also ends only that job. Then `is_running` returns `false` and `progress_of` keeps the last reported value.

The jobs tray marks a reported failure `FAILED` with its reason and keeps it across Home until you clear finished jobs. In an instrument process (macOS and Linux with Vulkan), the instrument host exits on the next frame after an attributed job faults or throws. If the status worker does not publish the failure first, the jobs tray marks an announced job `FAILED` with `instrument process disconnected`. If the status worker does not announce the job first, the tray omits it, while the Inspector still shows the crash-guard reason. The Event Log records a `job failed` row for each failure in the tray. Caliper App, or the instrument host in an instrument process, prints one line on stderr:

<!-- output: Caliper App jobs service failure diagnostic. -->
```
[jobs] job #3 "train" failed: SIGSEGV (invalid memory access)
[jobs] job #4 "load" failed: C++ exception: file not found
```

`jobs.v1` has no entry that reports failure, so a failed job looks like a finished job to an instrument. To tell them apart, have `fn` set a flag as its last statement and read that flag.

**Quarantine.** When Caliper App knows which instrument submitted a job, a fault or exception in the job quarantines that instrument. This matches a fault in `frame()`:

<!-- by hand: The job and quarantine paths implement these outcomes. No declaration maps callers to fault handling. -->
| Job submitted from | On a fault or exception |
|---|---|
| an instrument entry point (`create`, `initialize`, `frame`, `cleanup`, `destroy`), or another job submitted from one | The job fails, and the app quarantines the instrument before its next `frame()` call or teardown. Its status reads `crashed in background job "{label}": {fault}` (see [Refusal Messages](../../reference/refusal-messages.md#quarantined-messages)). With an instrument process, **Restart** starts a new process after a throw or a signal when process cleanup finishes. In an in-process host, a throw allows **Restart**, but a signal needs a host restart. |
| a thread the instrument started itself | The job fails. The instrument keeps running. |
| a Caliper C++ view part caller, through `caliper_core_get_service` | The job fails. No instrument is quarantined. |

A `frame()` that already runs when its job faults finishes before the quarantine takes effect. Every shipped instrument submits from `initialize()` or `frame()`. Thus the app attributes all of their jobs.

!!! warning "Containment, not isolation"
    After a signal, the guard leaves the job's stack with `siglongjmp`, so no destructors run. A lock that the job held stays held, and other instrument threads that wait on it block. A host service can hold its own lock while it reads instrument memory (`metrics.v1` `histogram` and `image`, `artifacts.v1` `put`, `feed.v1` reads and `log.v1`). If you pass a bad pointer to such a service, it faults with that lock held, and the next user of the service blocks. After a fault the process is suspect. Quarantine lets you see the failure and restart. Do not rely on it for safety.

**Cooperative cancellation.** `request_cancel(job)` sets a flag. It cannot interrupt a callback. Check `ctl->cancelled(ctl)` in each iteration and return promptly when it returns true. A request does not guarantee a return time.

**Lifetime of `user`.** The worker can use the pointer that you pass to `submit` until the callback returns. Keep that object alive for the full call. Caliper App joins workers for the instance before it calls `on_cleanup` and `destroy`.

**Shutdown.** Home, a workspace change and quit request cancellation. The frame loop keeps the job in the tray until the callback returns. A callback that ignores cancellation can prevent the page or the app from closing.

**Failed launch.** If `initialize` returns false, Caliper App refuses new jobs for that instance and requests cancellation of its jobs. It waits for all its workers to return before it calls `destroy`. It skips `on_cleanup` because initialization failed. When Caliper App runs instruments in process, the same rules apply if `initialize` throws, and it keeps the instance until restart, refresh, or quit. In that case, a restart fails while a job of that instance still runs. In an instrument process, when `initialize` throws an exception, the instrument host reports the fault and exits immediately without `destroy`.

**Finished workers.** In the app process, Caliper App joins a finished worker thread on the next `submit` or the next frame. In an instrument process (macOS and Linux with Vulkan), the instrument host joins a finished worker thread on the next `submit` or at shutdown. Thus a long session of short jobs does not accumulate threads.

A finished job stays in the job list until you clear it. When Caliper App closes an in-process instrument, for example at Home, it also removes the jobs of that instrument from the list. The tray still keeps each failed job. While the strip is open, the right end shows `N finished` and `clear finished`. The `+N more` button appears only when active and failed entries exceed the strip width. That button opens the full list, which also shows finished jobs.

**Ids.** `submit` returns a job id. Zero indicates a failure before allocation. A job that the scheduler refuses after allocation can still have a nonzero id. For an unknown id, `is_running` returns `false` and `progress_of` returns `0`. A finished job can retain its last progress value.

[MNIST Example](../mnist-example.md#background-training) shows how a job checks `cancelled()` and uses a mutex to publish its results.

## Instrument Process

The instrument host starts each job on a local worker thread. The job reports progress and checks for cancellation on that thread. The app shows its label, progress, and state in the Jobs tray. A cancel request from the tray reaches the worker on its next status update.

The app evicts the oldest finished remote job when the tray reaches its remote job limit. If all entries are active, the child retries new active jobs when space becomes available.
