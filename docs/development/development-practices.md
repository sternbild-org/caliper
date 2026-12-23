# Development Practices

This page gives the practices that every contributor, person or AI agent, follows. [System Architecture](system-architecture.md) says what the code is, [Code Conventions](code-conventions.md) says how to write it, and [Testing](testing.md) says how to prove a change. This page says how contributors do the work.

Each practice serves one goal, a good codebase for the maintainers who inherit it. A practice needs judgment. When a practice and the goal disagree in a case, the goal decides. The contributor then says so in the pull request.

## Practices

Each practice states its reason, because the reason decides a new case:

1. **Result for a maintainer.** Judge each choice by the result that a maintainer gets. A rule, a count or a check is a means that measures only a part of the result. A result that passes every check and that a maintainer rejects is wrong.
2. **Product code first.** Work that proves, polices or documents the process is worth its cost only where it protects the product. Such work does not change what a user gets. [Test Rules](testing.md#test-rules) in Testing apply this practice to tests.
3. **Fix at the cause.** When a fault appears, find what produces it and fix that, in one place. Add no guard, exception or second path beside the fault. A guard hides the fault while the cause stays, and a second path doubles the code. [Design Rules](testing.md#design-rules) and [Test Rules](testing.md#test-rules) in Testing apply this practice to waits, retries and failures.
4. **One source for each fact.** A list, a table, a name or a value that exists twice by hand differs after the next change to one copy. Generate the second copy from the first, or remove it. [Generated Files and Manual Mirrors](code-conventions.md#generated-files-and-manual-mirrors) in Code Conventions gives the generators.
5. **Separate, short lines of work.** Keep parallel lines of work apart and short, as [Parallel Work](#parallel-work) describes. Two branches that change one file conflict, and a branch that waits drifts from `main`.
6. **Size for one review.** Size each commit and pull request by what its reader judges at once. A part too small hides its purpose, and a part too large does not fit in one review. [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) in Code Conventions applies this practice. A file follows [Source File Structure](source-file-structure.md), which gives a file one component and states no size.
7. **Effort where it counts.** Spend effort where it removes a real wait or finds a real fault, in reviews, checks and builds alike. Effort by formula costs the same on every change and finds nothing on most of them.
8. **True reports.** A report states what ran, what did not run and what its proof covers. A claim is as large as its proof, because a reader acts on it. [Skip Reports](testing.md#skip-reports) in Testing and the [Plan Rules](../roadmap/plan.md#plan-rules) apply this practice. [Limits, Behaviors and Permissions](code-conventions.md#limits-behaviors-and-permissions) in Code Conventions states what counts as the reason for a value.

## Change Scope

A change does its task and nothing more, because its reviewer judges one task. A defect outside the task is not part of the change. It gets a GitHub issue, as [Product Faults](#product-faults) states.

Before you build a capability, look for an established tool or library that provides it. Then build only what is new, because an established tool brings its tests and its users.

## Product Faults

A product fault that a contributor finds becomes a GitHub issue. The issue states the behavior, what is known of the cause and how to see the fault. Documentation pages, the plan and the lists of pull requests do not track faults, because a reader looks for a fault in one place. An unconfirmed risk is also an issue, with the label `question`, and the issue states what proves or refutes it.

An issue records a fault and does not decide its fix. The person or agent that directs the work decides which fault gets its fix, when, and in which change. Each fix follows the practice Fix at the cause. A plain defect gets its fix in its own place. A fault whose cause is a missing part of the structure waits for the plan entry that adds that part, and the issue names the entry. A pull request that fixes a fault names the issue with `Closes`. Thus the issue closes at the merge.

## Parallel Work

Each line of work owns one area, such as a layer, a module or a set of pages. A change in another area goes to the owner of that area. [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) gives the check of open pull requests before an edit.

A branch lands small, complete steps on `main` early, and each step leaves `main` in a state that works. Stacks of branches stay shallow, because a change at the bottom forces a rebase of each branch above it.

A change to a mechanism that many files use comes in three steps. The first step adds the new interface beside the old one. The next steps move the callers, and the last step removes the old mechanism. The removal is part of the plan from the first step, because a second path that stays is a fault.

A change that touches every area runs alone, as a script where possible, because it conflicts with every other branch. A script can run again on the new `main` after other work lands. A generator writes each table that lists what the code contains, because hand-written shared pages are where parallel branches conflict.

## Returned Faults

A fault that returns shows that its cause is still present. When the same kind of fault appears a second time, find what produces it and fix that. Do not add a rule or a guard. A rule stops one form of the fault, and the cause then produces another form.

Four questions apply before a pull request is ready for review and at the end of each plan entry:

- Did a fault of an earlier change come back?
- Did two branches meet in one file, and why?
- Did a rule produce a result that a maintainer would reject?
- Did work wait, and for what?

When one answer is yes for the second time, the next action is a fix of the cause, not a new rule.
