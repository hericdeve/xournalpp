---
title: "A floating toolbar drag must end on any motion without the mouse button held, not only on release"
author: Hericdeve
date: 2026-11-07
branch: master
cost: { minutes: 1, tokens: 54641 }
id: l-47f0c805
scope: repo
status: active
src: agent
touches:
  - src/core/gui/FloatingCustomToolbar.cpp
---

## Decided
The drag flag can outlive its press, because the release is not always delivered to the toolbar's handlers. Drag state is therefore cleared in one shared place, and the motion handler ends the drag when it sees motion without button 1 held. Losing the grab or hiding the toolbar also ends it.

## Tried and ruled out
Relying on the button-release handler alone. That was the original design, and it left the bar glued to the pointer after hovering the page-switch buttons.

## Watch out
Changing page rebuilds or desensitises toolbar items, so the widget that received the press may be gone before the release arrives. Not reproduced at runtime; the cause comes from reading the code.

In the code:
- src/core/gui/FloatingCustomToolbar.cpp: endDrag(), onDragMotion, onGrabBroken
