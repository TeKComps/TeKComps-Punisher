#pragma once

// TeKComps: real mouse look. A game override adds the mouse's motion straight to the game's own camera angles
// (no stick dead zone, acceleration or turn-speed cap). The mouse-as-right-stick version stays as the fallback.
//
// TEK_MOUSE_LOOK = "camera" (default) or "stick" (settings.toml [controls] mouse_look). In camera mode the right-stick
// emulation leaves the mouse alone while a game hook takes it each frame (ps2_mouse_look::take); when no hook has
// taken it for a moment (menus, a game without a hook) the stick version runs as before.
// TEK_MOUSE_SENS (mouse_sensitivity, default 1.25) and TEK_MOUSE_INVERT=1 apply to both.
// TEK_MOUSE_LOOK_TEST=<dx>[,<dy>] (tests, where the real mouse is off): that many mouse counts every frame.
namespace ps2_mouse_look
{
    bool cameraMode();

    // v1.0.10: mouse look may be used at all (the FPS controls are on, TEK_MOUSE not 0). The game hooks are installed
    // whenever this is true, so F1 can switch Camera / Stick while the game runs (cameraMode() is read live).
    bool allowed();

    // The mouse motion since the last call, in radians at the default sensitivity scale (yaw: right = +,
    // pitch: mouse forward = - unless inverted). Returns false (and zeros) when there was none. Motion older than
    // a quarter second is dropped, so nothing piled up in a menu turns the camera when play resumes.
    bool take(float &yaw, float &pitch);

    // true while a hook took the mouse in the last quarter second (the stick emulation then stays out of the way)
    bool hookActive();

    // While the game is in its aim mode a hook multiplies take()'s motion by this: TEK_MOUSE_AIM_SENS
    // (settings.toml [controls] mouse_aim_sensitivity), 0.05-5, default 0.6.
    float aimScale();

    // TeKComps: hold to aim (settings.toml [controls] aim_hold, TEK_AIM_HOLD=1). The game's aim is a toggle (R3); a
    // game hook says each frame whether its aim mode is on (noteAimState: 0 off, 1 on, 2 changing), and the pad code
    // presses R3 by itself whenever that differs from "the aim key is held". -1 = not known (menus): R3 as usual.
    void noteAimState(int state);
    int aimState();
}
