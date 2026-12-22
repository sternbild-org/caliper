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
6. **Size of a change.** Size each file and commit by what its reader can judge at once. A part too small hides its purpose, and a part too large does not fit in one review. Put work that you prove and merge together in one pull request. Each pull request uses the hosted checks and the merge queue once, whatever its size. On 22 December 2026, one pull request took about 80 minutes of checks, 60 minutes in the queue and 13 of 50 Mac jobs. The [file shape rule](code-conventions.md#file-shape-unused-code-and-repeated-code) and [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) in Code Conventions apply this practice.
7. **Effort where it counts.** Spend effort where it removes a real wait or finds a real fault, in reviews, checks and builds alike. Effort by formula costs the same on every change and finds nothing on most of them.
8. **True reports.** A report states what ran, what did not run and what its proof covers. A claim is as large as its proof, because a reader acts on it. [Skip Reports](testing.md#skip-reports) in Testing and the [Plan Rules](../roadmap/plan.md#plan-rules) apply this practice. [Limits, Behaviors and Permissions](code-conventions.md#limits-behaviors-and-permissions) in Code Conventions states what counts as the reason for a value.

## Change Scope

A change does its task and nothing more, because its reviewer judges one task. A defect outside the task is not part of the change. Record the defect in a GitHub issue.

Fixes in one area can share a pull request because one set of checks can prove them together. Give each issue one commit and one `Closes #N.` line in the pull request description. Thus a reader can trace each fix to its issue.

Before you build a capability, look for an established tool or library that provides it. Then build only what is new, because an established tool brings its tests and its users.

## Parallel Work

Each line of work owns one area, such as a layer, a module or a set of pages. A change in another area goes to the owner of that area. [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) gives the check of open pull requests before an edit.

A branch holds small, complete commits, and each commit leaves the code in a state that works. Stacks of branches stay shallow, because a change at the bottom forces a rebase of each branch above it.

Set the base of the top pull request to `main`. Only that pull request enters the merge queue because its checks cover every commit in the stack. The lower pull requests merge with it.

A change to a mechanism that many files use comes in three steps. The first step adds the new interface beside the old one. The next steps move the callers, and the last step removes the old mechanism. The removal is part of the plan from the first step, because a second path that stays is a fault.

A change that touches every area runs alone, as a script where possible, because it conflicts with every other branch. A script can run again on the new `main` after other work lands. A generator writes each table that lists what the code contains, because hand-written shared pages are where parallel branches conflict. When a check reports a count, name the check and omit the count from shared pages. Each branch can change the count and cause a conflict.

## Returned Faults

A fault that returns shows that its cause is still present. When the same kind of fault appears a second time, find what produces it and fix that. Do not add a rule or a guard. A rule stops one form of the fault, and the cause then produces another form.

Four questions apply before a pull request is ready for review and at the end of each plan entry:

- Did a fault of an earlier change come back?
- Did two branches meet in one file, and why?
- Did a rule produce a result that a maintainer would reject?
- Did work wait, and for what?

When one answer is yes for the second time, the next action is a fix of the cause, not a new rule.
