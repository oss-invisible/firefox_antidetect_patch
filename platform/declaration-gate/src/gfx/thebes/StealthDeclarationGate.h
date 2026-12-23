/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef GFX_STEALTHDECLARATIONGATE_H
#define GFX_STEALTHDECLARATIONGATE_H

#include "StealthDeclaredPopup.h"
#include "Units.h"
#include "mozilla/Maybe.h"
#include "mozilla/Span.h"
#include "mozilla/StaticPrefs_zoom.h"
#include "mozilla/gfx/StealthCanvasProjection.h"
#include "nsString.h"
#include "nsPoint.h"

namespace mozilla {
namespace gfx {

/**
 * Is the stealth engine on?
 *
 * THIS EXISTS BECAUSE THE ANSWER WAS BEING RE-DERIVED IN NINE PLACES, IN FOUR
 * DIFFERENT SPELLINGS. Counted 2026-08-23: `hw_seed() > 0`, `hw_seed() <= 0`,
 * `hw_seed() > 0 &&`, and a bare assignment - spread across Element.cpp,
 * Navigator.cpp, CanvasRenderingContext2D.cpp, gfxDWriteFonts.cpp,
 * gfxFT2FontBase.cpp, nsMediaFeatures.cpp, and this file twice.
 *
 * That is engine rule 16 in its purest shape - the same FACT computed in more
 * than one place - and the failure mode is silent. The day "on" becomes two
 * conditions instead of one, whoever adds the second has to find nine sites,
 * and the tenth they miss raises no error: it keeps behaving like stock Firefox
 * on one surface while every other surface is spoofed, which is exactly the
 * kind of internal disagreement a detector looks for.
 *
 * The home is this header rather than a new one because the predicate is this
 * gate's own precondition: the comment on StealthAssertDeclarationsComplete
 * already says "only checked when the stealth engine is actually on", and two
 * of the nine sites were in this very file.
 *
 * A bare binary launched with no seed is stock Firefox and must behave like
 * stock Firefox. That is not an incomplete declaration, it is the absence of
 * one.
 */
inline bool StealthEngineActive() {
  return StaticPrefs::zoom_stealth_fpp_hw_seed() > 0;
}

/**
 * The canvas noise as the core declared it: the seed, or 0 when the
 * canvas is to be left exactly as drawn (the engine is off, or the canvas noise
 * is declared off, zoom.stealth.canvas.substitute_pixels), and the tolerance
 * that tells a blend of two colours from a neighbourhood with a third
 * (zoom.stealth.canvas.edge_tolerance, 0-255, refused at launch when missing). Every place that applies gfx::StealthProjectPixels
 * asks here, so the rule is written once.
 */
inline gfx::StealthCanvasNoise StealthCanvasNoiseDeclared() {
  if (!StealthEngineActive() ||
      !StaticPrefs::zoom_stealth_canvas_substitute_pixels()) {
    return gfx::StealthCanvasNoise::Off();
  }
  return {StaticPrefs::zoom_stealth_fpp_hw_seed(),
          StaticPrefs::zoom_stealth_canvas_edge_tolerance()};
}

/**
 * The GPU a page reads, declared as ONE pref: zoom.stealth.webgl.persona, three
 * lines `renderer=<text>`, `vendor=<text>` and `int_params=ENUM|value,...`
 * (one `\n` between them), in place of the three prefs this used to be.
 *
 * Why one: the persona file can change the GPU while the browser runs, and a
 * pref reaches a content process as one message in one task of that process
 * (ContentChild::RecvPreferenceUpdate, ContentChild.cpp:2288, then
 * Preferences::SetPreference). Three prefs were three messages, and a page that
 * read the renderer and then the parameters in one task could read the GPU of
 * the old declaration with the parameters of the new one.
 *
 * THE EXACT LIMIT. The one value holds for every SINGLE reading, and a reading
 * is one call: StealthReadWebGLPersona copies the pref under its lock and
 * parses the copy, so a call of getParameter answers from one value of the
 * declaration, never from the renderer of one and the parameters of another.
 * What is guaranteed beyond one reading depends on the thread:
 *  - the thread of the window: the pref is written on this thread, by the
 *    message above, so it does not change inside one task of the event loop (a
 *    task that spins a nested event loop, a synchronous XHR or a modal dialog,
 *    lets the message run and is no exception to rely on). Two getParameter
 *    calls in the same task read the same declaration: "never a mixed pair"
 *    holds for the window inside a task.
 *  - a worker: the pref is read from the worker's own thread under the lock
 *    while the window's thread may write it, so two getParameter calls in the
 *    same task may fall either side of a change. Every single answer is one of
 *    the two declared GPUs, the old or the new, whole; a pair taken by two
 *    calls can be (old, new).
 *  - the content processes receive the message at different moments: a frame of
 *    another site may read the old GPU for a few milliseconds while the window
 *    reads the new one.
 * The answer to getParameter(RENDERER or UNMASKED_*) also looks up the int
 * table once more after it (StealthWebGLParameterOverride, StealthWebGLParams.cpp
 * :205): a second reading of the pref, which replaces the answer only if the
 * declared int table has an entry for that parameter, and a declaration holds
 * integer parameters only, never RENDERER or UNMASKED_*.
 *
 * A line that is missing is an empty value, which the readers take as "not
 * declared" (the host's own strings); the launch gate refuses a declaration
 * without a renderer or a vendor. A key that is not one of the three, a line
 * with no `=` and a repeated key (the first wins) are skipped.
 */
struct StealthWebGLPersona {
  nsCString mRenderer;
  nsCString mVendor;
  nsCString mIntParams;
};

inline StealthWebGLPersona StealthParseWebGLPersona(const nsACString& aText) {
  StealthWebGLPersona persona;
  bool seenRenderer = false, seenVendor = false, seenIntParams = false;
  nsCString text(aText);
  int32_t start = 0;
  while (start <= int32_t(text.Length())) {
    int32_t end = text.FindChar('\n', start);
    if (end < 0) {
      end = int32_t(text.Length());
    }
    nsAutoCString line(Substring(text, start, end - start));
    line.Trim("\r");
    start = end + 1;
    const int32_t equals = line.FindChar('=');
    if (equals <= 0) {
      continue;
    }
    const nsAutoCString key(Substring(line, 0, equals));
    const nsAutoCString value(Substring(line, equals + 1));
    if (key.EqualsLiteral("renderer") && !seenRenderer) {
      persona.mRenderer = value;
      seenRenderer = true;
    } else if (key.EqualsLiteral("vendor") && !seenVendor) {
      persona.mVendor = value;
      seenVendor = true;
    } else if (key.EqualsLiteral("int_params") && !seenIntParams) {
      persona.mIntParams = value;
      seenIntParams = true;
    }
  }
  return persona;
}

// The one reading: the pref copied under its lock, parsed after. Any thread.
inline StealthWebGLPersona StealthReadWebGLPersona() {
  nsAutoCString text;
  {
    auto lock = StaticPrefs::zoom_stealth_webgl_persona();
    text = *lock;
  }
  return StealthParseWebGLPersona(text);
}

/**
 * Refuse to run with an incomplete declaration.
 *
 * Engine rule 7, in the form the owner dictated on 2026-08-09: a value whose
 * domain is finite - or infinite but with the set of values the whole web
 * actually uses finite - lives ONLY in the core. One source. No compiled
 * copy in the engine, not even as a floor. And if the declaration is missing,
 * the engine REFUSES: it does not invent a default and it does not ask the
 * machine.
 *
 * That last sentence is what this exists to enforce, because the two obvious
 * alternatives are both worse and both have already happened here. Falling back
 * to the host is a measurable leak: a CFF webfont diverged on 108 of 150
 * measureText fields between Windows and Linux because one path dropped through
 * to FreeType. Falling back to a compiled constant is not a leak but it is two
 * numbers for one fact, which is how the taskbar height ended up written in
 * four places in two languages, three of which were 48 and one of which was 40.
 *
 * Refusing is loud, immediate, and impossible to mistake for working. The
 * failure it replaces was silent by construction: a page served with a value
 * from the machine looks exactly like a page served correctly.
 *
 * Only checked when the stealth engine is actually on. A bare binary launched
 * with no seed is stock Firefox and must behave like stock Firefox - that is
 * not an incomplete declaration, it is the absence of one.
 */
void StealthAssertDeclarationsComplete();

/**
 * Whether the CSS scale the page reads through (layout.css.devPixelsPerPx) is
 * the scale the window geometry was declared at: the declared CSS screen width
 * times the scale a page lives at (app units per CSS pixel over the whole
 * number of app units per device pixel, as Gecko computes it, not the nominal
 * scale) is the declared device work-area width, within one device pixel.
 * False for a non-positive scale (the host's own, -1) or width.
 * StealthAssertDeclarationsComplete refuses when this is false.
 */
bool StealthScaleMatchesDeclaration(float aDevPixelsPerPx,
                                    int32_t aScreenWidth,
                                    int32_t aAvailDeviceWidth);

/**
 * The window frame and the maximized window, in DEVICE pixels.
 *
 * One function per fact, read by everyone who can be asked it, instead of each
 * caller reading the prefs for itself. That is not tidiness. On 2026-08-09 three
 * DOM getters were moved onto the declaration - screenX/screenY,
 * mozInnerScreenX and mozInnerScreenY - and the event path was not, because
 * nothing connected the two in the source. The result was a contradiction a
 * page reads with one subtraction:
 *
 *     event.screenX - event.clientX === window.mozInnerScreenX
 *
 * holds on every real Firefox, because both sides come from the same widget.
 * With the geometry declared in one place and the events still asking the
 * widget, it held on NONE of 45 events on Windows and none of 20 on Linux,
 * against 0 failures out of 6 on stock.
 *
 * DEVICE pixels since firefox-38 (known bugs B258, B261). The previous
 * declaration was four CSS integers - a window at (0, 0), no side border, the
 * content 85 below - read the same for every window. Retail Firefox 151 on
 * Windows 11, measured at the four persona scales, says otherwise: a maximized
 * window sits a resize border OFF the screen on three sides (-8 at 100%) and is
 * two borders wider than the work area; its content starts 85 device pixels
 * below the screen top at 100% and 107 at 125%, i.e. 85.6 CSS, a value no CSS
 * integer can carry; and a popup has its own frame and its own position. In
 * device pixels that is one rule, and each reader converts with its window's
 * own scale and Gecko's rounding, as it does for the real values.
 *
 * Nothing() when the engine is off, which is stock Firefox and not an
 * incomplete declaration. When the engine is on they never fall back: a missing
 * declaration goes to StealthAssertDeclarationsComplete(), and the gate has
 * already refused at launch in the parent.
 */
struct StealthWindowFrame {
  // Invisible resize border, on the left, right and bottom of every window and
  // on the top of a popup.
  int32_t mBorder;
  // A maximized window: from the screen top to the content top.
  int32_t mMaximizedUi;
  // A popup: from the window top (border included) to the content top.
  int32_t mPopupUi;
  // A popup: from the window top (border included) to the top of its client
  // area. An out-of-process frame that has not received its first matrix reads
  // the client origin: the popup's position plus (mBorder, mPopupClientTop).
  int32_t mPopupClientTop;
  // The smallest window with a caption Windows allows, the outer size
  // (SM_CXMINTRACK, SM_CYMINTRACK at the declared scale). The real window is
  // clamped to it on every platform, and a popup's declared outer size too.
  int32_t mMinTrackWidth = 0;
  int32_t mMinTrackHeight = 0;
  // A restored main window: from the window top to the content top, at the
  // normal and at the compact UI density, and the scale (CSS to device) the
  // density rule reads its height at.
  int32_t mNormalUi = 0;
  int32_t mCompactUi = 0;
  float mScale = 1.0f;
};
Maybe<StealthWindowFrame> StealthDeclaredWindowFrame();

/**
 * The maximized main window: (-border, -border), the work area plus a border on
 * each side. Device pixels; the caller divides by its window's scale.
 */
Maybe<LayoutDeviceIntRect> StealthDeclaredMaximizedWindow();

/**
 * The top-left of the maximized main window: (-border, -border). Pure: the one
 * place the maximized window's position is written, read by
 * StealthDeclaredMaximizedWindow and StealthDeclaredClientOrigin.
 */
LayoutDeviceIntPoint StealthMaximizedWindowTopLeft(
    const StealthWindowFrame& aFrame);

/**
 * The declared content origin D on screen, in device pixels: (0, 0) in
 * fullscreen; a popup's position plus (border, popup UI); the maximized
 * window's content (0, maximized UI) otherwise. Pure. The one place D is
 * written: the chrome offset of a declared window is D minus the client origin.
 */
LayoutDeviceIntPoint StealthDeclaredContentOrigin(
    const StealthWindowFrame& aFrame,
    const Maybe<LayoutDeviceIntPoint>& aPopupWindowOrigin, bool aFullscreen);

/**
 * The declared CLIENT origin on screen, in device pixels: the top-left of the
 * top-level window's client area, which is where an out-of-process iframe that
 * has laid out but has not received its first matrix reads mozInnerScreenX/Y
 * (round 7 of the retail captures, WINDOW_GEOMETRY_FRAME_EARLY.csv: Mozilla's
 * matrix is then Translation(0), so the frame reads the window's client
 * origin). Fullscreen: (0, 0), the content is the screen. A popup (its declared
 * position in aPopupWindowOrigin): that position plus (border, popup client
 * top). The maximized main window: the declared maximized window's top-left
 * plus (border, border), which is (0, 0). Pure.
 */
LayoutDeviceIntPoint StealthDeclaredClientOrigin(
    const StealthWindowFrame& aFrame,
    const Maybe<LayoutDeviceIntPoint>& aPopupWindowOrigin, bool aFullscreen);

/**
 * The declared work area in device pixels: {0, 0, avail_device_width,
 * avail_device_height}. The maximized window is this plus a border on each side
 * (StealthDeclaredMaximizedWindow). Nothing() when the engine is off.
 */
Maybe<LayoutDeviceIntRect> StealthDeclaredAvailDeviceRect();

/**
 * The declared screen in DEVICE pixels: {0, 0, device_width, device_height}
 * from zoom.stealth.screen.device_width/device_height (the core declares them,
 * the panel the persona has, at its scale). The declared Screen of the real
 * screen helpers is built from it (widget/StealthDeclaredScreen), so the screen
 * the widgets and layout read is the declared one and not the host's. Nothing()
 * when the engine is off.
 */
Maybe<LayoutDeviceIntRect> StealthDeclaredScreenDeviceRect();

/**
 * The size a window a profile has never stored gets from browser-init.js
 * (onBeforeInitialXULLayout, :129-135), on the declared work area in CSS
 * pixels: the width attribute is min(0.9 * availWidth, 1280) and the height
 * min(0.9 * availHeight, 1040), both read as integers (truncated), and the
 * window is maximized only when the width is below 1280 AND the height is
 * below 1040 (compared before the truncation, as the script does).
 */
struct StealthFreshProfile {
  CSSIntSize mSize;
  bool mMaximized;
};
StealthFreshProfile StealthFreshProfileSize(const CSSIntSize& aAvailCss);

/**
 * The margins from the client area to the window of a top-level window in its
 * normal size mode, as Windows 11 builds them (nsWindow::
 * NormalSizeModeClientToWindowMargin), from the declared frame. A window
 * without a custom titlebar (a popup a page opens) has the resize border on
 * the left, right and bottom and, on top, the declared client top (border and
 * caption, mPopupClientTop). A window with a custom titlebar (the main
 * window) has the border on the left, right and bottom and nothing on top: the
 * titlebar is the page's own (DefaultMargins() minus NormalWindowNonClientOffset()
 * is zero on top). Pure.
 */
LayoutDeviceIntMargin StealthDeclaredClientToWindowMargin(
    const StealthWindowFrame& aFrame, bool aCustomTitlebar);

/**
 * The same margins for a window in the maximized size mode: the window sits a
 * resize border off the screen on every side (StealthDeclaredMaximizedWindow),
 * so the client area is the window less a border on the left, right and bottom
 * and, on top, the border for a window with a custom titlebar (the page's own
 * titlebar starts at the screen top) or the declared client top for a popup
 * (its caption). A maximized popup of no size is the work area plus a border
 * on each side, and its client area the work area less the caption. Pure.
 */
LayoutDeviceIntMargin StealthDeclaredMaximizedClientToWindowMargin(
    const StealthWindowFrame& aFrame, bool aCustomTitlebar);

/**
 * Where a popup is declared to sit at birth, in DEVICE pixels, computed from
 * declared inputs only (the work area, the frame, the scale, the positions the
 * other browser windows are declared at). Retail's rule, read in the 159
 * source and measured in round 5 (RetailCaptures popup-frame): the markup's
 * position, the stagger, the constrain; then SizeOpenedWindow's clamp. Every
 * constant below is Firefox's own, with its line; none is a pref.
 */

// browser.xhtml:17, screenX="4" screenY="4" on the root, applied by
// AppWindow::LoadPositionFromXUL (AppWindow.cpp:1126-1199) to a popup too.
constexpr int32_t kStealthPopupXulPosition = 4;
// AppWindow::StaggerPosition: the step and the slop,
// in CSS pixels, turned into device pixels with the screen's scale.
// STEALTH-MIRROR(appwindow-stagger-position) AppWindow::StaggerPosition of
// AppWindow.cpp at FIREFOX_159_0_RELEASE.
constexpr int32_t kStealthPopupStaggerOffsetCss = 22;
constexpr int32_t kStealthPopupStaggerSlopCss = 4;
// AppWindow::CreateNewContentWindow: the window a popup
// is created with, 615 x 480, before its chrome has loaded.
// STEALTH-MIRROR(appwindow-new-content-window)
// AppWindow::CreateNewContentWindow of AppWindow.cpp at FIREFOX_159_0_RELEASE.
constexpr int32_t kStealthPopupInitialWidth = 615;
constexpr int32_t kStealthPopupInitialHeight = 480;
// SizeOpenedWindow: a size the page gave is
// at least 100 CSS pixels.
// STEALTH-MIRROR(sizeopenedwindow-size) SizeOpenedWindow of nsWindowWatcher.cpp
// at FIREFOX_159_0_RELEASE.
constexpr int32_t kStealthPopupMinContentCss = 100;

/**
 * SizeOpenedWindow's clamp of one axis (nsWindowWatcher.cpp): when
 * the window ends past aAvailEnd it is moved back so it ends there, then it
 * does not start before aAvailStart. Device pixels.
 *
 * A copy of Mozilla's arithmetic, kept only for the declared position and the
 * gtests: the source is SizeOpenedWindow (nsWindowWatcher.cpp), which
 * also clamps the real popup window to the work area (the work area of the screen the
 * window is on) right after our hook. At every port,
 * compare this function with those lines: if Mozilla's clamp changes, this copy
 * changes with it, and the gtest
 * TheRealPopupIsAskedForTheDeclaredPositionAndMozillasClampLeavesIt is red
 * until it does.
 *
 * STEALTH-MIRROR(popup-clamp-axis) SizeOpenedWindow, nsWindowWatcher.cpp at FIREFOX_159_0_RELEASE
 */
int32_t StealthClampPopupAxis(int32_t aPosition, int32_t aWindowSize,
                              int32_t aAvailStart, int32_t aAvailEnd);

/**
 * AppWindow::StaggerPosition (AppWindow.cpp:1347-1470) on the declared
 * positions of the other browser windows (aOthers: the maximized main window
 * at (-border, -border), other popups at their declared position, never their
 * real one). The window is aWindowSize device pixels, the screen is aAvail.
 * Returns aStart when nothing collides.
 */
LayoutDeviceIntPoint StealthStaggerPopupPosition(
    const LayoutDeviceIntPoint& aStart, float aScale,
    Span<const LayoutDeviceIntPoint> aOthers,
    const LayoutDeviceIntSize& aWindowSize, const LayoutDeviceIntRect& aAvail);

/**
 * nsWindow::ConstrainPosition on Windows (nsWindow.cpp:2318-2381) with
 * nsIWidget::ConstrainPositionToBounds (nsIWidget.cpp:1724-1755): the work
 * area inflated by the resize border (aBorder: left, right and bottom), the
 * window kept inside it; a window at (0, 0) is left alone.
 */
LayoutDeviceIntPoint StealthConstrainPopupPosition(
    const LayoutDeviceIntPoint& aPoint, const LayoutDeviceIntSize& aWindowSize,
    const LayoutDeviceIntRect& aAvail, int32_t aBorder);

/**
 * Where the REAL popup window is asked to go: the declared position. Mozilla's
 * own conversion is real desktop = declared device /
 * DevicePixelsPerDesktopPixel(), which is 1 on a real window on Windows and on
 * Xvfb, so a declared device position and a desktop position are the same
 * number and nothing is converted. SizeOpenedWindow's own clamp
 * (nsWindowWatcher.cpp:2434-2452) then runs against the declared work area and
 * leaves a popup the declared rule already placed inside it.
 */
DesktopIntPoint StealthRealPopupPosition(const LayoutDeviceIntPoint& aDeclared);

/**
 * What the page asked for in window.open's features, as SizeOpenedWindow sees
 * it. Left and top are device pixels (CalcSizeSpec's desktop pixels, which are
 * device pixels on Windows); width and height are CSS pixels.
 */
struct StealthPopupRequest {
  Maybe<int32_t> mLeft;
  Maybe<int32_t> mTop;
  // The width and height the page gave, outer or inner; Nothing() when it gave
  // none, and the popup is then the initial window.
  Maybe<int32_t> mWidth;
  Maybe<int32_t> mHeight;
  // True when the size is the content's (innerWidth / width), so the chrome is
  // added to it; false for an outer size.
  bool mWidthIsInner = false;
  bool mHeightIsInner = false;
};

/**
 * Does a window the page opens stay as the window store made it? Retail
 * Firefox on Windows with a maximized main window stores sizemode "maximized"
 * (StealthStoredWindowOuterSize is the size it stores with it); every new
 * popup's browser.xhtml reads that store and maximizes, and SizeOpenedWindow
 * then neither sizes nor moves a popup the page gave no size and no position
 * (nsWindowWatcher.cpp, the SetPositionDesktopPix and the SetSize at the end
 * of SizeOpenedWindow). True when the request has none of the four: such a
 * popup is the declared maximized window (StealthDeclaredMaximizedWindow). A
 * popup with a size or a position is restored to normal by that request and
 * is sized from the stored window.
 */
bool StealthPopupOpensMaximized(const StealthPopupRequest& aRequest);

/**
 * The declared device position of a popup at birth; a popup that opens
 * maximized (StealthPopupOpensMaximized) is at (-border, -border). aFrame is the declared
 * window frame (only the border and the popup UI are read), aAvail the
 * declared work area, aScale layout.css.devPixelsPerPx, aOthers the declared
 * positions of the other navigator:browser windows.
 *
 * The base is the markup's position, staggered and constrained; an axis the
 * page gave replaces it; then the clamp of SizeOpenedWindow keeps the window
 * inside the work area, on both axes, with the window's size as Firefox
 * computes it: the CSS size (max(100, height) + chrome, the 100 only when the
 * page gave a size, as it is before the work area cuts it) times the screen's
 * nominal scale, rounded (nsWindowWatcher.cpp:2430-2433).
 */
LayoutDeviceIntPoint StealthDeclaredPopupPosition(
    const StealthPopupRequest& aRequest, const StealthWindowFrame& aFrame,
    const LayoutDeviceIntRect& aAvail, float aScale,
    Span<const LayoutDeviceIntPoint> aOthers);

/**
 * The declared outer size of a popup at birth, device pixels: the window the
 * sizing arithmetic (StealthPopupWindowSize) makes of the page's features on the
 * declared frame and work area, with the stored window's size as the spec
 * (StealthStoredWindowOuterSize). It is the size the position's clamp needs
 * before the window is sized; the window a page reads is the real one, which
 * Mozilla's own arithmetic sizes on the same inputs. An inner size goes through
 * the model; an outer size (SizeOpenedWindow sets it as it is) is at least
 * kStealthPopupMinContentCss and at most the work area; a popup with no size
 * and no position (StealthPopupOpensMaximized) is the declared maximized
 * window, the work area plus a border on each side; a popup with a position
 * but no size is the stored window.
 */
LayoutDeviceIntSize StealthDeclaredPopupOuterSize(
    const StealthPopupRequest& aRequest, const StealthWindowFrame& aFrame,
    const LayoutDeviceIntRect& aAvail, float aScale);

/**
 * The window a page's window.open(..., 'width=W,height=H') makes, with Mozilla's
 * sizing arithmetic (browser-init.js, AppWindow's SizeShell, SizeOpenedWindow,
 * SizeShellToWithLimit) on declared inputs, in device pixels. The model of the
 * real sequence that the headless widget runs on the declared screen and
 * frame, so a gtest can pin it to retail's cells (Firefox 159 on Windows 11).
 *
 *   R(x) = floor(x + 0.5); apd = app units per device pixel at the nominal
 *   scale s, round(60 / s); the scale a window is sized at is L = 60 / apd, not
 *   s (nsIBaseWindow::UnscaledDevicePixelsPerCSSPixel). css(d) = R(d * apd /
 *   60), what a page reads of a device size; win(d) = R(d / L), what Mozilla's
 *   window code makes of one (AppWindow, nsWindowWatcher).
 *   spec: the window's outer size in CSS pixels when it is born: the stored
 *     outer size of the main window (StealthStoredWindowOuterSize).
 *   W0 = R(min(spec, avail) * L), the born window, device pixels.
 *   C0 = W0 - NC - T, the content it had (T is the popup's toolbar height, on
 *     the height only).
 *   E = R(css(C0) * L), the content as the element's client size gives it back.
 *   ch = win(W0) - win(E), the chrome in CSS pixels, on an axis the page asked.
 *   The asked size A (CSS pixels, at least 100) is cut when A + ch is more than
 *     the work area over the nominal scale (device avail / s, not rounded) to
 *     the whole number of that less ch; the position clamp reads A + ch before
 *     the cut (StealthPopupSizing::mWindowCss).
 *   Both axes asked: window = W0 + R(A * L) - E, content = R(A * L) + C0 - E
 *     (device pixels).
 *   One axis asked: window = R((A + ch) * L) on it; the other keeps W0.
 *   Neither asked: the window stays W0.
 */
struct StealthPopupSizingInput {
  // The nominal scale (layout.css.devPixelsPerPx); the scale a window is sized
  // at comes from it (see above).
  float mScale = 1.0f;
  // screen.availWidth/availHeight, CSS pixels (integers, as nsScreen answers).
  CSSIntSize mAvailCss;
  // The work area, device pixels: SizeOpenedWindow cuts a window by it over
  // the nominal scale, not by the CSS pixels a page reads.
  LayoutDeviceIntSize mAvailDevice;
  // Window minus client area, device pixels (StealthDeclaredClientToWindowMargin).
  LayoutDeviceIntSize mNonClient;
  // Client area minus content, device pixels (the popup's toolbar: height only).
  LayoutDeviceIntSize mToolbar;
  // The window's outer size when born, CSS pixels.
  CSSIntSize mSpec;
};

struct StealthPopupSizing {
  // The outer window and its content, device pixels.
  LayoutDeviceIntSize mWindow;
  LayoutDeviceIntSize mContent;
  // The window in CSS pixels as SizeOpenedWindow keeps it for the position
  // clamp: the asked size plus the chrome before the work area cuts it, and on
  // an axis not asked the born window.
  CSSIntSize mWindowCss;
};

// The inner size the page asked for in window.open's features, CSS pixels.
// Nothing() on an axis it did not ask.
struct StealthPopupAsk {
  Maybe<int32_t> mWidth;
  Maybe<int32_t> mHeight;
};

StealthPopupSizing StealthPopupWindowSize(const StealthPopupSizingInput& aInput,
                                          const StealthPopupAsk& aAsk);

// The outer size, CSS pixels, that browser-init sizes a window to: the
// browser-init attribute (client size) plus win(NC) on each axis.
CSSIntSize StealthFreshPopupSpec(const CSSIntSize& aAttribute,
                                 const LayoutDeviceIntSize& aNonClient,
                                 float aScale);

/**
 * The outer size, CSS pixels, that retail stores for a maximized main window
 * (AppWindow::MaybeSavePersistentPositionAndSize 500 ms after the maximize:
 * the restored size, which is the window browser-init sized before it was
 * maximized) and that every new window reads back: the fresh profile's
 * attribute (StealthFreshProfileSize on the work area aAvailCss) plus win(NC)
 * is the outer size the window is sized to, in device pixels R(spec * L), and
 * the stored value is that window less the non-client area aNonClient (the
 * main window's: StealthDeclaredClientToWindowMargin with a custom titlebar),
 * turned into CSS pixels by the window code (AppWindow.cpp:1954), plus
 * win(NC) again (L and win are in StealthPopupSizingInput):
 *
 *   S = win(R((attr + win(NC)) * L) - NC) + win(NC)
 *
 * Measured on retail Firefox 159 on Windows 11: 1296x936 at scale 1, 1294x741
 * at 1.25, 1168x611 at 1.5 and 733x504 at 2 (a 1600x1200 device screen). At
 * 1.75 (the same screen, work area 1600x1116) S is 831x575, and a popup is
 * born as a 1466x1015 window, as capture r14 (cell a, popup_sizes) measures.
 */
CSSIntSize StealthStoredWindowOuterSize(const CSSIntSize& aAvailCss,
                                        const LayoutDeviceIntSize& aNonClient,
                                        float aScale);

/**
 * The window store of a maximized main window, as AppWindow::GetPersistentValue
 * reads it for the browser window's main-window entry: sizemode "maximized",
 * the outer size StealthStoredWindowOuterSize in CSS pixels, and the position
 * kStealthPopupXulPosition (browser.xhtml's own screenX="4" screenY="4", the
 * position a window restored from the maximized state returns to). The
 * engine's main window is always declared maximized, so this is what retail
 * stores for it. Nothing() when the engine is off or the declaration (work
 * area, frame, scale) is missing: Mozilla's value is then the answer.
 */
struct StealthStoredWindow {
  CSSIntSize mOuter;
  int32_t mScreenX;
  int32_t mScreenY;
};
Maybe<StealthStoredWindow> StealthStoredMainWindow();

// What the page reads of a device size, CSS pixels: R(device * apd / 60), apd
// the app units per device pixel at aScale (nsDeviceContext, as
// CSSIntRect::FromAppUnitsRounded); at 1.75 apd is 34, so 1600 reads 907.
int32_t StealthCssOfDevice(int32_t aDevice, float aScale);

/**
 * Does a window answer the DECLARED outer size, or its own real one?
 *
 * The declaration stands in for a real window that exists. In a content
 * process the outer size of an out-of-process iframe is whatever the parent
 * last sent (BrowserChild::RecvUpdateDimensions); until the first message the
 * rect is empty, and retail answers outerWidth/outerHeight 0x0 together with
 * innerWidth/innerHeight 0x0. aRealOuter is that real size (the tree owner's
 * GetSize(), device pixels). 0x0 is "the window has no size yet": a real 0
 * stays 0, as on retail, and the declared window is not put over it - a page
 * would read an outer window of 1936x1048 around an inner one of 0x0, which
 * no retail window is. Any other real size is replaced by the declaration,
 * unchanged.
 */
bool StealthOuterSizeIsDeclared(const LayoutDeviceIntSize& aRealOuter);

/**
 * The state of the top-level window that the declared window is built from.
 * Everything in it is the top's DECLARED state, except the top's real inner
 * size, which only sizes a popup (layout depends on it, so it stays real) and
 * the real outer size, which only says whether a window has a size yet.
 */
struct StealthDeclaredWindowState {
  // Was the top-level window opened as a popup (window.open with features)?
  bool mPopup = false;
  // The popup's declared position, device px; Nothing() until it is declared
  // (the guard: Firefox's markup position, kStealthPopupXulPosition).
  Maybe<LayoutDeviceIntPoint> mPopupPosition;
  // The popup's declared outer size, device px; Nothing() until it is declared
  // (the guard: the top's inner size plus the declared frame).
  Maybe<LayoutDeviceIntSize> mPopupOuter;
  // Was the browser window restored from the maximized state? Read for a main
  // window only: a popup has a declared rect of its own.
  bool mRestored = false;
  // The bar the restored window showed before the client's content: compact?
  bool mWasCompact = false;
  // Is the top-level window in fullscreen (the top-level widget's size mode)?
  bool mFullscreen = false;
  // The top's real inner size, device px. Read for a popup and for a restored
  // main window.
  LayoutDeviceIntSize mTopInner;
  // The real outer size of the window being declared, device px. 0x0 is a
  // window that has not been sized yet (StealthOuterSizeIsDeclared).
  LayoutDeviceIntSize mRealOuter;
  // Is the window an out-of-process frame in the top-level one? Its chrome
  // offset is 0 (BrowserChild asserts it): the frame's place in the top
  // document is in the matrix it receives, and the top's chrome offset is
  // carried by the top tab alone.
  bool mBridged = false;
};

/**
 * What the parent sends a content process in a DimensionInfo about the window,
 * declared: the outer rect (position and size), the client offset (the window
 * origin W is rect.TopLeft() + clientOffset) and the chrome offset.
 */
struct StealthDeclaredDimensions {
  LayoutDeviceIntRect mRect;
  LayoutDeviceIntPoint mClientOffset;
  LayoutDeviceIntPoint mChromeOffset;
};

/**
 * The declared window of a top-level window, device pixels. Pure: the declared
 * frame, the declared maximized window and the declared screen are arguments.
 * It never reads the real position of anything, so it gives the same answer
 * whatever real rect it is asked about.
 *
 *   maximized: rect = aMaximized; client offset = client origin - rect origin
 *     = (border, border); chrome offset (0, maximized UI).
 *   restored: rect = ((4, 4), top inner + (2 border, ui + border)), where ui
 *     is the normal one when (top inner height + normal ui), in CSS px, is at
 *     least 720, the compact one below (browser.js gUIDensity, 36 / H > 0.05);
 *     client offset (border, 0), the custom titlebar leaving no top margin;
 *     chrome offset (0, ui).
 *   popup: rect = (declared position, declared outer size (the guard: top
 *     inner + (2 border, popup UI + border))); client offset (border, client top); chrome offset
 *     (0, popup UI - client top).
 *   fullscreen: rect = (0, 0, aScreen); both offsets 0.
 *
 * A window with no real size yet (mRealOuter 0x0) stays empty: f(0x0) = 0x0,
 * and its offsets are 0, as on retail before the first layout.
 */
StealthDeclaredDimensions StealthDeclaredWindowDimensions(
    const StealthWindowFrame& aFrame, const LayoutDeviceIntRect& aMaximized,
    const LayoutDeviceIntSize& aScreen, const StealthDeclaredWindowState& aState);

/**
 * StealthDeclaredWindowDimensions with the declared frame, maximized window
 * and screen of the prefs; the screen is the declared one in device pixels
 * (StealthDeclaredScreenDeviceRect), never the CSS screen times a scale.
 * Nothing() when the engine is off.
 */
Maybe<StealthDeclaredDimensions> StealthDeclaredWindowDimensionsNow(
    const StealthDeclaredWindowState& aState);

/**
 * A window.moveTo/moveBy/resizeTo/resizeBy request, in declared space, as the
 * content process sends it: each coordinate is absolute, device px, and only
 * the ones the page changed are present.
 */
struct StealthOuterRequest {
  Maybe<int32_t> mX;
  Maybe<int32_t> mY;
  Maybe<int32_t> mWidth;
  Maybe<int32_t> mHeight;
};

/**
 * The same request for the real window. The page sees the declared outer rect
 * aDeclared and the window really has aReal, so a coordinate the page moves by
 * d moves the real window by d: real = aReal + (request - aDeclared), on each
 * axis. For the size that is the request, minus the declared frame, plus the
 * real frame, when the inner size is the same on both sides. Pure.
 */
StealthOuterRequest StealthRealOuterRequest(
    const StealthOuterRequest& aRequest, const LayoutDeviceIntRect& aDeclared,
    const LayoutDeviceIntRect& aReal);

/**
 * The popup's new declared outer size after an OUTER request (resizeTo,
 * resizeBy): the requested sides over the current ones.
 */
LayoutDeviceIntSize StealthRequestedOuterSize(
    const StealthOuterRequest& aRequest,
    const LayoutDeviceIntSize& aDeclaredOuter);

/**
 * The same after an INNER request: the declared window grows by what the inner
 * size grows by (aTopInner is the inner size before the request).
 */
LayoutDeviceIntSize StealthOuterSizeAfterInnerRequest(
    const StealthOuterRequest& aInnerRequest,
    const LayoutDeviceIntSize& aDeclaredOuter,
    const LayoutDeviceIntSize& aTopInner);

/**
 * The popup's new declared position after a request: the requested
 * coordinates over the current declared position. Nothing() when the request
 * moves nothing.
 */
Maybe<LayoutDeviceIntPoint> StealthRequestedPosition(
    const StealthOuterRequest& aRequest,
    const LayoutDeviceIntPoint& aDeclaredPosition);

/**
 * The colour depth the persona declares (zoom.stealth.screen.color_depth), or 0
 * when none is declared, in which case the caller carries on as stock Firefox.
 *
 * Read where the Screen objects are built (widget/StealthDeclaredScreen), so
 * nsDeviceContext::GetDepth(), which nsScreen::PixelDepth and the colour media
 * feature read, answers it and not the display the user actually has, which is
 * a host value inside a persona that claims to be a particular Windows machine.
 *
 * It survived every cross-OS comparison we ran, and the reason is worth
 * keeping: both development machines are 24-bit, so the field AGREED across
 * platforms and looked declared. Agreement is not declaration - an absence of
 * difference is not evidence of a shared source, and this is the field that
 * proved it. Found by the field-by-field declaration audit,
 * which asks for the source in the code rather than for equality in the
 * measurement.
 */
int32_t StealthDeclaredPixelDepth();

}  // namespace gfx
}  // namespace mozilla

#endif  // GFX_STEALTHDECLARATIONGATE_H
