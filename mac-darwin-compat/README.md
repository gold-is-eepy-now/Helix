# Mac/Darwin compatibility experiment

This directory contains an **experimental compatibility project**, not a
working macOS application runtime. It includes Mach-O parsing, Darwin/Mach
syscall translation scaffolding, a Mac-like filesystem model, plist and bundle
parsing, Mach-port abstractions, command-line utilities and small native GUI
examples.

The code and tests are useful for exploring the shape of a Darwin personality
on Helix. They do not establish that arbitrary macOS binaries can be loaded,
linked, executed or displayed.

## Implemented components

- **Mach-O parser:** reads 64-bit Mach-O headers and selected load commands,
  segments, sections, symbols, dylib references and entrypoint metadata.
  Parsing a file is not the same as loading and executing it.
- **Darwin syscall translation:** contains a partial mapping layer for selected
  BSD syscall numbers and Mach traps. It is not a complete Darwin ABI; syscall
  argument layouts, memory semantics, signals, threads and kernel contracts
  are not comprehensively implemented.
- **Mach ports:** provides an experimental port/rights/message model. It is not
  a complete implementation of Mach IPC semantics.
- **Mac-like filesystem:** models a macOS-style directory tree, path behavior
  and extended attributes in the compatibility subsystem. It is not an APFS
  or HFS+ filesystem driver.
- **Plist and bundle support:** parses property lists and reads selected
  `Info.plist` bundle metadata. Bundle recognition is not equivalent to
  launching an application bundle.
- **CLI and GUI examples:** includes utilities and small built-in Calculator
  and TextEdit-style examples. The AppKit-to-X11 code is a compatibility
  experiment, not a general Cocoa/AppKit implementation.

## Build and test

```sh
make -C mac-darwin-compat all
make -C mac-darwin-compat test
```

The tests exercise parser, data-structure and translation behavior using
synthetic or controlled inputs. They are not a test of running arbitrary
third-party macOS applications on Helix.

## Not demonstrated

- General execution of Mach-O binaries from macOS installations.
- dyld, shared-library loading, symbol binding and the full macOS ABI.
- Complete Darwin BSD syscall or Mach trap compatibility.
- Real Foundation, Cocoa, AppKit, CoreGraphics or IOKit framework support.
- Running unmodified third-party `.app` bundles.
- A production APFS/HFS+ implementation or macOS security model.

The project should be described as a parser/translation and subsystem prototype
until an actual Mach-O application can be loaded, linked and run end-to-end
under Helix with documented test evidence.
