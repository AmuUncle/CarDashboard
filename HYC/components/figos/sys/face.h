// (the OS's own side of fig_face.h)
#pragma once
#include "fig_face.h"

/// The progress of the app's ongoing activity (0…1, −1 indeterminate or none): the launcher's ring.
float fig_ongoing_progress(const struct fig_app *app, bool *has);
// ----- the OS's (home.c, os.c) -----
/// The face drawn through f at alpha a (the home pager's page). settled: the face page is centered and at rest, so
/// home will draw the classic face's hands separately as the moving part; when false fig__face_draw draws the hands
/// itself (they would otherwise appear in neither pass during a transition or a page drag).
void fig__face_draw(const fig_xf_t *f, float a, bool settled);
/// PLAN-021: the face's moving part (the classic face's hands), over fig__face_draw. Only the settled live classic
/// face returns anything; every other face draws whole in fig__face_draw and has no moving part (0 boxes).
void fig__face_draw_moving(const fig_xf_t *f, float a);
int fig__face_moving_boxes(int b[][4], int max);
void fig__face_step(float dt, bool visible);
/// A tap on the face (screen px); true when something took it.
bool fig__face_tap(float x, float y);
void fig__face_press(float x, float y, bool down);
/// A drag on the face while the picker or the editor is up (else false: the pager's).
bool fig__face_drag(int phase, int axis, float dx, float dy, float v);
/// The picker / editor is up (the face's horizontal swipes are theirs, its EdgeButton is "Edit").
bool fig__face_editing(void);
/// Long press: the picker. Leaves the picker or the editor (the top button, home).
void fig__face_picker(void);
void fig__face_leave(void);
/// The picker from anywhere (Settings › Face, the power menu): home, then the picker, also when an app is the face.
void fig__face_change(void);
/// The face's name (the app's when an app is the face).
const char *fig__face_name(void);
/// The screen woke: the wake motion.
void fig__face_wake(void);
const char *fig__face_edge(int *icon, bool *tonal);
void fig__face_edge_tap(void);
/// The slots' choices read again from the settings.
void fig__face_reload(void);
/// A product's default provider for a slot ("md", "b": a face's code and a slot's id), tried before the OS's
/// defaults; NULL: none. The OS's definition is weak and returns NULL: a product defines its own to replace it.
const char *fig__face_product_default(const char *face, const char *slot);
