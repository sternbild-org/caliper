# Caliper Contributor Guide

Caliper is a live instrument bench for machine learning models. A person and an AI agent build interactive instruments on a running model, during training or inference. The instruments show what the model does and why, and they change it.

This file is the entry point for every contributor, person or AI agent. It gives the read order of the reference and names the few rules that no machine checks. The reference pages hold every rule, and this file restates none of them.

## Read Order

Read these pages in this order before a first change:

1. [System Architecture](docs/development/system-architecture.md) gives the properties of a clean codebase, the layers, the command path, the place of new work and the migration state.
2. [Code Conventions](docs/development/code-conventions.md) gives the rules for production code, documentation, commits and pull requests.
3. [Testing](docs/development/testing.md) gives the test suite design, the test rules, the suites and the real-model gate.
4. [Development Practices](docs/development/development-practices.md) gives the practices of the work, the scope of a change, the record of product faults as GitHub issues, the method for parallel work and the response to a returned fault.
5. [Plan](docs/roadmap/plan.md) gives the current trajectory and the order of its entries.
6. [Glossary](docs/reference/glossary.md) gives the one name of each concept.

For work on the interface, also read [UI Principles](docs/development/ui-principles.md).

## Unchecked Rules

The reference pages hold every rule. This list names the rules that no tool checks, and each contributor keeps them:

- **Same pull request.** See [Documentation](docs/development/code-conventions.md#documentation) in Code Conventions.
- **Real-model acceptance.** See [Test Kinds](docs/development/testing.md#test-kinds) and [Local Real-Model Gate](docs/development/testing.md#local-real-model-gate) in Testing.
- **No time thresholds.** See [Design Rules](docs/development/testing.md#design-rules) in Testing and [Limits, Behaviors and Permissions](docs/development/code-conventions.md#limits-behaviors-and-permissions) in Code Conventions.
- **Reason for each limit and rule.** See [Limits, Behaviors and Permissions](docs/development/code-conventions.md#limits-behaviors-and-permissions) in Code Conventions.
- **Agent identity.** See [Commits and Pull Requests](docs/development/code-conventions.md#commits-and-pull-requests) in Code Conventions.
- **Plan ownership.** See [Plan Rules](docs/roadmap/plan.md#plan-rules) in the Plan.

## Build and Test Commands

[Setup and Build](docs/development/setup-and-build.md) gives the commands for every build target and for the documentation checks. [Testing](docs/development/testing.md) gives the command for each test suite.
