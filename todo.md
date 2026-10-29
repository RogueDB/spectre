Nice to Have
[Phase 7] vLLM / Local LLM Code Intelligence (Async Inference)
[Phase 9] Static Code Analysis (Duplicate Rolling Window, Cyclomatic Complexity)

MVP Todo:

Active:

Validate:
Add support for Windows on PowerShell and Command Prompt.

```text
rogue/
├── BUILD.bazel
│
├── algorithms/
│   ├── BUILD.bazel
│   ├── search.cpp
│   ├── search.h
│   └── search.rs
│
├── document/ 
│   ├── BUILD.bazel
│   ├── appearance.h
│   ├── buffer.cpp
│   ├── buffer.h
│   ├── gap_buffer.cpp
│   ├── gap_buffer.h
│   ├── tree_sitter_wrapper.cpp
│   └── tree_sitter_wrapper.h
│
├── actor/
│   ├── BUILD.bazel
│   ├── agent.h
│   ├── input.cpp
│   ├── input.h
│   ├── movement.cpp
│   ├── movement.h
│   ├── user.cpp 
│   └── user.h
│
├── view/
│   ├── BUILD.bazel
│   ├── menu_view.cpp
│   ├── menu_view.h
│   ├── render_region.h
│   ├── view_buffer.cpp
│   ├── view_buffer.h
│   ├── window.cpp
│   └── window.h
│
├── workspace/
│   ├── BUILD.bazel
│   ├── control_lease.h
│   ├── workspace.cpp
│   └── workspace.h
│
├── menus/
│   ├── BUILD.bazel
│   ├── menu_common.cpp
│   ├── menu_common.h
│   ├── menu_model.h
│   ├── menu_sources.cpp
│   └── menu_sources.h
│
├── compositor/
│   ├── BUILD.bazel
│   ├── compositor.cpp
│   ├── compositor.h
│   ├── session.cpp
│   └── session.h

```

Overall Structure
```
->  Owning
~~> Non-Owning

App (main)
  -> TerminalGuard (raw mode, signals, poll loop)
  -> Session (spectre.conf + spectre.hist persistence & autosave tick)
       ~~> Compositor
  -> Compositor
       -> 1+ Workspaces
       -> 1  User (Actor)
       -> 0+ Agents (Actor)
       -> 1  Menu (View + Backend: List | Replace | Graph + ScratchPreview Buffer)
            ~~> Buffer* (live preview), HistoryGraph*, JjClient*
       -> 1  Dual ViewBuffer (physicalFront / physicalBack + terminal flush)
       -> 1  HistoryStore (commitId -> HistoryGraph; lazy base via JjClient)
       -> 1  LanguageServices (TreeSitter adapters, future LSP/diagnostics)

User (Actor)
  -> Input, Mode, Macros, Tags, YankRegister
  ~~> active Workspace*, HistoryGraph*, Buffer* (via Tags)

Agent (Actor)
  -> AgentState, Task Queue (future)
  ~~> assigned Workspace*, HistoryGraph*

Workspace
  -> Name, WorkingDirectory, JjClient, ControlLease, PendingEditCapture
  -> BSP LayoutNode Tree + Overlays
  -> 1+ Windows
  -> 1+ Buffers (Guaranteed Default Help Buffer)
  ~~> 0..1 User*, 0..1 Agent*, HistoryGraph*, LanguageServices*

Window
  -> Viewport (cursor, scroll, preferredCol, bounds, z-depth) + local ViewBuffer
  ~~> 1 Buffer*

Buffer
  -> GapBuffer, FilePath, Language, Styles/Tags, Version
```

Build the self-contained Tree-sitter indexer and Go-to-Definition menu first, then layer cursor-level AST context and Insert-mode completion on top. Validating the full pipeline on **C/C++** first lets you dogfood it on your own repo before adding query tables for the remaining 7 languages.

1. **Build the in-memory RepoSymbolIndex:** intelligence/repo_symbol_index.{h,cpp} — zero UI changes.
Define the flat symbol table (`IndexedSymbol`: `m_name`, `m_kind`, `m_ownerType`, `m_returnType`, `m_filePath`, `m_lineNumber`, `m_signature`, `m_isImplementation`) and inverted lookup maps:

* `m_byFile`: file path to symbol indices (enables O(1) single-file replacement on save).
* `m_membersByType` and `m_baseTypesByType`: short type name to member indices and inherited base types.
* `m_defsByName`: short symbol name to definitions and implementations.
* `m_importsByFile`: file path to resolved `#include` / `import` targets for dependency-tier boosting.

Guard reads and writes with `std::shared_mutex` so background indexing never blocks the UI thread, and unit-test merging, inheritance lookup, and file replacement with synthetic records.


2. **Implement the Tree-sitter SymbolExtractor for C/C++:** intelligence/symbol_extractor.{h,cpp}.
Reuse the `TSLanguage*` grammars already linked in `//document` to parse a source buffer and emit one `FileSymbols` snapshot per file:

* `#include` directives (to populate `m_importsByFile`).
* Classes, structs, enums, and base-class lists.
* Member variables and member functions tagged with `m_ownerType` and raw return/field type text.
* Standalone / file-`static` functions and out-of-line `ClassName::method(...)` definitions (flagged `m_isImplementation = true`).


3. **Wire background indexing and save-time refresh into Workspace:** Reuses existing getSearchableFiles() walker.
On workspace open, enumerate repo files with `getSearchableFiles()` and parse them across a `std::thread` worker pool (`N - 1` cores, one `TSParser` per thread since `TSParser` is not thread-safe).

Hook buffer save (and optionally debounced edits) to re-run `SymbolExtractor` on that single file and call `replaceFileSymbols()` in a few milliseconds.


4. **Ship Go-to-Definition and Implementation lookup:** First user-facing milestone — reuses existing MenuSource UI.
Add `SymbolLookupSource` using your existing `MenuModel`, preview pane, and `acceptActiveMenu` jump path:

* Extract the identifier under the cursor via Tree-sitter.
* Query `m_defsByName` in `RepoSymbolIndex` and merge live definitions from any dirty open buffers.
* Format options as `[Def]` and `[Impl]` with file, line, and signature preview, filtered live with `matchQueryAgainstLine`.


5. **Build cursor-level AstContext extraction:** intelligence/ast_context.{h,cpp}.
Inspect the active `Buffer`'s Tree-sitter AST at the cursor byte offset to produce the local completion context:

* **Trigger and prefix:** Detect member access (dot or arrow), scope resolution (`::`), or untyped completion, plus the partial identifier prefix to replace.
* **Error-tolerant scope walk:** Step past Tree-sitter `ERROR` nodes (common right after typing a dot or arrow) to collect the enclosing class/struct, local variables, parameters, and current-file declarations.
* **Candidate type set:** For member access, collect all plausible receiver types — explicit variable/parameter types, enclosing class for `this`/`self`, outer and inner arguments for templates/smart pointers, and return-type tokens from `RepoSymbolIndex` signatures for `auto` or chained calls.


6. **Implement the tiered CompletionEngine:** intelligence/completion_engine.{h,cpp}.
Merge `AstContext` (live buffer truth) with `RepoSymbolIndex` (imported dependencies and repo fallback), deduplicating by `(name, kind, ownerType)` so unsaved edits override stale index entries.

Assign wide tier offsets (`tier * 100000`) so tiers never invert, and rank items inside each tier with `scoreBestSubstringMatch` and `scoreBestFuzzyTokenMatch` from `menus/menu_common.h`:

* **Typed:** Direct candidate member variables, direct candidate member functions, then inherited/secondary candidate members.
* **Untyped:** Enclosing member variables, enclosing member functions, locals/parameters, file-static/standalone functions, file classes/structs, then repeat for imported dependencies.


7. **Wire the Insert-mode popup and expand to all 9 languages:** UI integration + multi-language rollout.
Render a cursor-anchored completion overlay via `Workspace::m_overlays` in `Mode::Insert`. Bind `Tab` / `Up` / `Down` / `Enter` / `Esc` to cycle, accept, or dismiss, replacing only the partial prefix inside the active `beginEditCapture` group so undo stays atomic.

Once C/C++ works end-to-end, add `SymbolExtractor` query tables and `AstContext` node mappings for Go, JavaScript, Rust, Java, C#, Python, and Protobuf, plus an optional `(path, mtime, size)` disk cache for instant cold starts.
