Nice to Have
[Phase 7] vLLM / Local LLM Code Intelligence (Async Inference)

Outstanding
Multiple workspaces mounted in different directories within a single Spectre.
- Workspaces displayed as a top bar.
- Need to be able to name a Workspace.
- Each Workspace has its own Session details stored in its directory.
- Need to be able to close a workspace.
- Need to be able to navigate to a workspace.

Quality of Life:
Allow for # + j|k for faster movement through undo/redo history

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
