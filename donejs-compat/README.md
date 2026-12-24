# donejs-compat

An experimental freestanding C11 JavaScript interpreter/runtime project.

## Current scope

The source implements an AST-based interpreter and a collection of JavaScript
language/runtime features, including functions, lexical environments, objects,
arrays, exceptions, classes, template literals, destructuring and arrow
functions. It also contains CommonJS-style module support and built-in module
prototypes, plus Promise/microtask/timer/event-loop code.

These feature lists describe the implementation in this repository. They do
not establish full ECMAScript conformance, Node.js compatibility, or the
ability to run arbitrary DoneJS applications.

## Build and test

The normal test target is a **hosted self-test**:

```sh
make test
```

The freestanding build target produces a library:

```sh
make lib CC=x86_64-elf-gcc
```

A successful hosted self-test validates the interpreter code on the build
host. A successful freestanding library build validates compilation for the
target toolchain. Neither result proves that the runtime is integrated into
Helix's boot image or can execute a real application on Helix.

## Not yet demonstrated

- Integration as a runnable native Helix userspace program.
- Full ECMAScript conformance and broad compatibility with browser or Node
  APIs.
- Running a real DoneJS project end-to-end on Helix.
- Performance, memory and long-running stability under the Helix kernel.

Treat this as an active runtime experiment rather than a completed DoneJS port.
