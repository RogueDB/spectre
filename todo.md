# Repo Misc.
- Swap to `stable` and `latest` branch paradigm.
  - Update README.md on jj workflow.
  
Order: Bugs -> Static Code -> Workspaces -> Terminal -> AI

# Architecture Rework
Shifting to an async cooperative event driven architecture. v1 architecture passes references that cross boundaries with directed diamonds everywhere, constantly checks mode and input/action, and maximum call depth of 16.

The new architecture will flatten the call graph, use mode and action as a compile-time pre-determined set of actions, and completely decouple the various processes into non-blocking for the renderer and input specifically. This will increase performance by drastically dropping latency while allowing for the opportunity to optimize RAM utilization and CPU utilization in processes such as undo/redo history, static code analysis, treesitter parsing, AI integration, file and buffer management, indexing, and session state.

As a by-product, cyclomatic complexity, max call depth, and total lines of code should reduce significantly.

## AI Issues
Context accuracy and significant bloat.

## Terminal
Command history with up and down arrow keys.
Color for the terminal.

## Misc. (Formatting, External Dependencies)
- Add a way to add external dependencies folders for auto-complete only
 
# Quality of Life
- Allow for # + j|k for faster movement through undo/redo history

# Technical Debt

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

Status: llm_engine_load: device 'cuda' was requested but no CUDA platform is available in this build/process (an explicitly named device is never silently replaced — mirror of llm/config/device.py:61-66; use device=auto or device=cpu, or run a CUDA build on a machine with a usable GPU)  