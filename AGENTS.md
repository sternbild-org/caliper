# Caliper Contributor Guide

Caliper is a live instrument bench for machine learning models. A person and an AI agent build interactive instruments on a running model, during training or inference. The instruments show what the model does and why, and they change it.

This file is the entry point for every contributor, person or AI agent. It gives the read order of the reference and the few rules that no machine checks. The reference pages hold everything else, and this file restates none of it.

## Read Order

Read these pages in this order before a first change:

1. [System Architecture](docs/development/system-architecture.md) gives the properties of a clean codebase, the layers, the command path, the place of new work and the migration state.
2. [Code Conventions](docs/development/code-conventions.md) gives the rules for production code, documentation, commits and pull requests.
3. [Testing](docs/development/testing.md) gives the test rules, the suites and the local real-model gate.
4. [Milestones](docs/roadmap/milestones.md) gives the plan and the order of the work.
5. [Glossary](docs/reference/glossary.md) gives the one name of each concept.

For work on the interface, also read [UI Principles](docs/development/ui-principles.md).

## Unchecked Rules

No tool checks the rules below, and each contributor keeps them. The reference pages hold every other rule:

- **Same pull request.** A change to behavior or structure changes its reference page in the same pull request.
- **Real-model acceptance.** A feature is accepted on a real model through the path that a person uses. Synthetic fixtures do not replace that run.
- **No time thresholds.** Tests, protocol and interface wait for events, and they never fail on a slow computer. The only time guard is the job limit of CI.
- **Agent identity.** An AI agent commits under an agent identity with an `@agents.invalid` address, never under the identity of a person.
- **Plan ownership.** The plan entries and `docs/roadmap/direction.md` change only on the word of the project owner. Agents do not add roadmap items.

## Build and Test Commands

[Setup and Build](docs/development/setup-and-build.md) gives the commands for every build target and for the documentation checks. [Testing](docs/development/testing.md) gives the command for each test suite.
