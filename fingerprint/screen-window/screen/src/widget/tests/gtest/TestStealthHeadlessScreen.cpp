/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The headless screen is the declared screen (widget/headless/
// StealthHeadlessScreen) and the frame of a headless window is the declared
// Windows frame (widget/headless/StealthHeadlessFrame, the pure margin in
// gfx/thebes/StealthDeclarationGate). The expected frame is the one measured
// on retail Firefox 159.0 on Windows 11 build 26100 at the four persona scales
// (the same captures as dom/events/test/gtest/TestStealthWindowGeometry.cpp).
//
// The helper of ours (StealthHeadlessScreenHelper) builds the screen from the
// declaration and is held here by constructing it. The rebuild that installs it
// (StealthRebuildHeadlessScreen) needs a headless parent process with no window
// and no graphics platform yet, which a gtest process is not; it is proved by
// the wrapper's host gate, which reads screen.width/height and the window's
// outer size of a fresh engine. What a gtest can hold is that it does nothing
// when it is not asked to: the engine off, or no headless run.

#include "StealthDeclarationGate.h"
#include "Units.h"
#include "gtest/gtest.h"
#include "mozilla/Preferences.h"
#include "mozilla/ScopeExit.h"
#include "mozilla/widget/Screen.h"
#include "mozilla/widget/ScreenManager.h"
#include "mozilla/widget/StealthHeadlessFrame.h"
#include "mozilla/widget/StealthHeadlessScreen.h"
#include "nsIWidget.h"
#include "nsIWidgetListener.h"

using namespace mozilla;

namespace {

const char* const kPrefs[] = {
    "zoom.stealth.fpp.hw_seed",
    "zoom.stealth.screen.frame_border",
    "zoom.stealth.screen.maximized_ui",
    "zoom.stealth.screen.popup_ui",
    "zoom.stealth.screen.popup_client_top",
    "zoom.stealth.screen.avail_device_width",
    "zoom.stealth.screen.avail_device_height",
    "zoom.stealth.screen.device_width",
    "zoom.stealth.screen.device_height",
    "layout.css.devPixelsPerPx",
};

// The engine on, declaring a 1920x1080 panel at 125% with a 1032 device pixel
// work area and the frame of that scale; everything back as it was at the end.
class Declared {
 public:
  Declared() {
    Preferences::SetInt("zoom.stealth.fpp.hw_seed", 7);
    Preferences::SetInt("zoom.stealth.screen.frame_border", 9);
    Preferences::SetInt("zoom.stealth.screen.maximized_ui", 106);
    Preferences::SetInt("zoom.stealth.screen.popup_ui", 89);
    Preferences::SetInt("zoom.stealth.screen.popup_client_top", 38);
    Preferences::SetInt("zoom.stealth.screen.avail_device_width", 1920);
    Preferences::SetInt("zoom.stealth.screen.avail_device_height", 1032);
    Preferences::SetInt("zoom.stealth.screen.device_width", 1920);
    Preferences::SetInt("zoom.stealth.screen.device_height", 1080);
    Preferences::SetFloat("layout.css.devPixelsPerPx", 1.25f);
  }
  ~Declared() {
    for (const char* pref : kPrefs) {
      Preferences::ClearUser(pref);
    }
  }
};

// The frame of retail at one scale: border, maximized UI, popup UI, client top.
struct RetailFrame {
  double mScale;
  gfx::StealthWindowFrame mFrame;
};

const RetailFrame kRetailFrames[] = {
    {1.0, {8, 85, 72, 31}},
    {1.25, {9, 106, 89, 38}},
    {1.5, {11, 109, 106, 45}},
    {2.0, {13, 146, 140, 58}},
};

}  // namespace

// With the engine off every answer is Mozilla's: a bare binary is stock Firefox.
TEST(StealthHeadlessScreen, TheEngineOffAnswersMozillasValues)
{
  for (const char* pref : kPrefs) {
    Preferences::ClearUser(pref);
  }
  const LayoutDeviceIntRect host(0, 0, 1366, 768);
  EXPECT_EQ(widget::StealthHeadlessScreenRect(host), host);
  EXPECT_EQ(widget::StealthHeadlessAvailRect(host), host);
  EXPECT_EQ(widget::StealthHeadlessScale(CSSToLayoutDeviceScale()).scale,
            CSSToLayoutDeviceScale().scale);
}

// With the engine on the screen of our helper is the declared one: the device
// size, the work area and the scale the core declared, and Mozilla's other
// arguments of the constructor. The helper hands its Screen to the screen
// manager, which is put back as it was.
TEST(StealthHeadlessScreen, TheDeclaredScreenIsTheScreenTheHelperBuilds)
{
  const Declared declared;
  nsTArray<RefPtr<widget::Screen>> saved =
      widget::ScreenManager::GetSingleton().CurrentScreenList().Clone();
  auto restore = MakeScopeExit([&] {
    widget::ScreenManager::Refresh(std::move(saved));
  });

  const widget::StealthHeadlessScreenHelper helper(
      *gfx::StealthDeclaredScreenDeviceRect());
  RefPtr<widget::Screen> screen =
      widget::ScreenManager::GetSingleton().GetPrimaryScreen();
  ASSERT_TRUE(screen);
  EXPECT_EQ(screen->GetRect(), LayoutDeviceIntRect(0, 0, 1920, 1080));
  EXPECT_EQ(screen->GetAvailRect(), LayoutDeviceIntRect(0, 0, 1920, 1032));
  EXPECT_EQ(screen->GetCSSToLayoutDeviceScale(widget::Screen::IncludeOSZoom::No)
                .scale,
            1.25f);
  EXPECT_EQ(screen->GetDPI(), 96.0f);
  EXPECT_FALSE(screen->GetIsHDR());
  EXPECT_EQ(screen->GetSDRContentBrightness(), 80.0f);
  EXPECT_EQ(screen->GetHDRPeakBrightness(), 1000.0f);
}

// The three answers on their own: the avail rectangle handed the screen
// rectangle the helper just built is the declared work area, not that rectangle.
TEST(StealthHeadlessScreen, TheThreeAnswersAreTheDeclaredValues)
{
  const Declared declared;
  const LayoutDeviceIntRect hostRect(0, 0, 1366, 768);
  const LayoutDeviceIntRect screen = widget::StealthHeadlessScreenRect(hostRect);
  EXPECT_EQ(screen, LayoutDeviceIntRect(0, 0, 1920, 1080));
  EXPECT_EQ(widget::StealthHeadlessAvailRect(screen),
            LayoutDeviceIntRect(0, 0, 1920, 1032));
  EXPECT_EQ(widget::StealthHeadlessScale(CSSToLayoutDeviceScale()).scale,
            1.25f);
}

// A scale that is not declared (the host's own, -1) leaves Mozilla's.
TEST(StealthHeadlessScreen, ANonPositiveScaleLeavesMozillasScale)
{
  const Declared declared;
  Preferences::SetFloat("layout.css.devPixelsPerPx", -1.0f);
  EXPECT_EQ(widget::StealthHeadlessScale(CSSToLayoutDeviceScale(2.0f)).scale,
            2.0f);
}

// The CSS screen the page reads is the device screen over the scale, and the
// work area is the device work area over it: the two declarations agree
// (zoom.stealth.screen.width is 1536 at 125% of 1920).
TEST(StealthHeadlessScreen, TheDeviceScreenOverTheScaleIsTheCssScreen)
{
  const Declared declared;
  const LayoutDeviceIntRect screen =
      widget::StealthHeadlessScreenRect(LayoutDeviceIntRect());
  const float scale = widget::StealthHeadlessScale(CSSToLayoutDeviceScale()).scale;
  EXPECT_EQ(int32_t(float(screen.Width()) / scale), 1536);
  EXPECT_EQ(int32_t(float(screen.Height()) / scale), 864);
}

// Not asked to rebuild: the engine is off in this process, so Mozilla's helper
// stays and the screens are the ones they were.
TEST(StealthHeadlessScreen, TheRebuildDoesNothingWithTheEngineOff)
{
  for (const char* pref : kPrefs) {
    Preferences::ClearUser(pref);
  }
  const nsTArray<RefPtr<widget::Screen>> before =
      widget::ScreenManager::GetSingleton().CurrentScreenList().Clone();
  widget::StealthRebuildHeadlessScreen();
  EXPECT_FALSE(gfx::StealthEngineActive());
  EXPECT_EQ(widget::ScreenManager::GetSingleton().CurrentScreenList(), before);
}

// The margin from the client area to the window, in the normal size mode, as
// Windows 11 builds it from the declared frame: a popup (no custom titlebar)
// has the border on the left, right and bottom and the client top on top; the
// main window (custom titlebar) has the border on the left, right and bottom
// and nothing on top. LayoutDeviceIntMargin is (top, right, bottom, left).
TEST(StealthClientToWindowMargin, APopupHasTheBorderAndTheCaption)
{
  for (const RetailFrame& retail : kRetailFrames) {
    SCOPED_TRACE(retail.mScale);
    const gfx::StealthWindowFrame& f = retail.mFrame;
    const LayoutDeviceIntMargin margin =
        gfx::StealthDeclaredClientToWindowMargin(f, false);
    EXPECT_EQ(margin, LayoutDeviceIntMargin(f.mPopupClientTop, f.mBorder,
                                            f.mBorder, f.mBorder));
  }
  // The values at 100%: a client area 31 below the window top, 8 in from the
  // left and right and 8 above the bottom: a 500x400 client area is a 516x439
  // window.
  const LayoutDeviceIntMargin at100 =
      gfx::StealthDeclaredClientToWindowMargin(kRetailFrames[0].mFrame, false);
  EXPECT_EQ(at100, LayoutDeviceIntMargin(31, 8, 8, 8));
  EXPECT_EQ(at100.LeftRight(), 16);
  EXPECT_EQ(at100.TopBottom(), 39);
}

TEST(StealthClientToWindowMargin, TheMainWindowHasTheBorderAndNoTitlebar)
{
  for (const RetailFrame& retail : kRetailFrames) {
    SCOPED_TRACE(retail.mScale);
    const gfx::StealthWindowFrame& f = retail.mFrame;
    EXPECT_EQ(gfx::StealthDeclaredClientToWindowMargin(f, true),
              LayoutDeviceIntMargin(0, f.mBorder, f.mBorder, f.mBorder));
  }
}

// The size a headless window reports to its listener is its bounds minus the
// margin, never negative.
TEST(StealthClientToWindowMargin, TheClientSizeIsTheBoundsMinusTheMargin)
{
  const LayoutDeviceIntMargin popup =
      gfx::StealthDeclaredClientToWindowMargin(kRetailFrames[1].mFrame, false);
  // 125%: the 643x597 window of a 500x400 popup has a client area of 625x550
  // (18 and 47 of margin), the 499 pixel tall content and the 51 of its toolbar.
  EXPECT_EQ(widget::StealthClientSizeWithin(LayoutDeviceIntSize(643, 597), popup),
            LayoutDeviceIntSize(625, 550));
  EXPECT_EQ(widget::StealthClientSizeWithin(LayoutDeviceIntSize(10, 10), popup),
            LayoutDeviceIntSize(0, 0));
  EXPECT_EQ(widget::StealthClientSizeWithin(LayoutDeviceIntSize(643, 597),
                                            LayoutDeviceIntMargin()),
            LayoutDeviceIntSize(643, 597));
}

// A maximized window sits a border off the screen on every side, so its client
// area is the window less a border on the left, right and bottom and, on top,
// the border (a window with a custom titlebar: the page's own titlebar starts
// at the screen top) or the client top (a popup: its caption). A main window
// maximized at the four scales has the work area as its client area; a
// maximized popup of no size is a 1920x968 content at 100% (1936x1048 window,
// less the popup UI of 72 and a border of 8 at the bottom; retail Firefox 159
// on Windows, measured).
TEST(StealthClientToWindowMargin, AMaximizedWindowHasTheBorderOnEverySide)
{
  const LayoutDeviceIntSize workArea[] = {
      LayoutDeviceIntSize(1920, 1032), LayoutDeviceIntSize(1920, 1020),
      LayoutDeviceIntSize(1920, 1008), LayoutDeviceIntSize(1600, 1104)};
  size_t i = 0;
  for (const RetailFrame& retail : kRetailFrames) {
    SCOPED_TRACE(retail.mScale);
    const gfx::StealthWindowFrame& f = retail.mFrame;
    EXPECT_EQ(gfx::StealthDeclaredMaximizedClientToWindowMargin(f, true),
              LayoutDeviceIntMargin(f.mBorder, f.mBorder, f.mBorder, f.mBorder));
    EXPECT_EQ(gfx::StealthDeclaredMaximizedClientToWindowMargin(f, false),
              LayoutDeviceIntMargin(f.mPopupClientTop, f.mBorder, f.mBorder,
                                    f.mBorder));
    const LayoutDeviceIntSize window(workArea[i].width + 2 * f.mBorder,
                                     workArea[i].height + 2 * f.mBorder);
    // The main window's client area is the work area.
    EXPECT_EQ(widget::StealthClientSizeWithin(
                  window,
                  gfx::StealthDeclaredMaximizedClientToWindowMargin(f, true)),
              workArea[i]);
    i++;
  }
  // The popup at 100%: 1936x1048 less a border on each side, the client top
  // and the bottom border is 1920x1009; the toolbar (72 - 31 = 41 high) is the
  // rest of the popup UI, so the content is 1920x968.
  const gfx::StealthWindowFrame& f = kRetailFrames[0].mFrame;
  const LayoutDeviceIntSize client = widget::StealthClientSizeWithin(
      LayoutDeviceIntSize(1936, 1048),
      gfx::StealthDeclaredMaximizedClientToWindowMargin(f, false));
  EXPECT_EQ(client, LayoutDeviceIntSize(1920, 1009));
  EXPECT_EQ(client.height - (f.mPopupUi - f.mPopupClientTop), 968);
}

namespace {

// The widget listener of a window: the size it was last told.
class ListenerSizeRecorder final : public nsIWidgetListener {
 public:
  void WindowResized(nsIWidget*, const LayoutDeviceIntSize& aSize) override {
    mSize = Some(aSize);
  }
  Maybe<LayoutDeviceIntSize> mSize;
};

}  // namespace

// A headless top-level window has ONE client area, and every reader gets it:
// the listener (told by HeadlessWidget::ResizeInternal), the widget's own
// getters (GetClientSize and GetClientBounds, read by the chrome docshell's
// first size, ResizeClient and the compositor), and the margin and offset
// (NormalSizeModeClientToWindowMargin, GetClientOffset). RED on the old code:
// the listener was told the bounds minus the declared margin, while HeadlessWidget
// had no getters of its own, so GetClientBounds was the full bounds at offset 0
// and the margin was empty: two client areas, and Mozilla's rounding on the
// wrong one (624 device pixels instead of 625 at 125%). The window is created
// as a page's popup is: no app window, so no custom titlebar, and the popup
// margin (the border, the client top) at 125%.
TEST(StealthClientToWindowMargin, ANormalWindowHasOneClientArea)
{
  const Declared declared;
  const gfx::StealthWindowFrame& f = kRetailFrames[1].mFrame;
  const LayoutDeviceIntMargin margin =
      gfx::StealthDeclaredClientToWindowMargin(f, false);
  const LayoutDeviceIntRect bounds(40, 30, 643, 597);

  ListenerSizeRecorder listener;
  RefPtr<nsIWidget> window = nsIWidget::CreateHeadlessWidget();
  ASSERT_TRUE(window);
  window->SetWidgetListener(&listener);
  ASSERT_TRUE(NS_SUCCEEDED(window->Create(nullptr, bounds, widget::InitData())));
  window->Resize(DesktopSize(bounds.Width(), bounds.Height()), false);

  // The 643x597 window of a 500x400 popup at 125%: a 625x550 client area.
  const LayoutDeviceIntSize client =
      widget::StealthClientSizeWithin(bounds.Size(), margin);
  EXPECT_EQ(client, LayoutDeviceIntSize(625, 550));
  ASSERT_TRUE(listener.mSize.isSome());
  EXPECT_EQ(*listener.mSize, client);
  EXPECT_EQ(window->GetClientSize(), client);
  EXPECT_EQ(window->GetClientBounds(),
            LayoutDeviceIntRect(bounds.X() + margin.left, bounds.Y() + margin.top,
                                client.width, client.height));
  EXPECT_EQ(window->GetClientBounds().Size(), *listener.mSize);
  EXPECT_EQ(window->GetClientOffset(),
            LayoutDeviceIntPoint(margin.left, margin.top));
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(), margin);
  EXPECT_EQ(window->NormalSizeModeClientToWindowSizeDifference(),
            LayoutDeviceIntSize(margin.LeftRight(), margin.TopBottom()));
  window->SetWidgetListener(nullptr);
}

// The same in the maximized size mode: the margin is the maximized one (a
// border on every side for a window with a custom titlebar, the client top on
// top for a popup, which this window is), and the listener and the getters
// still agree. The normal-mode margin getter stays the normal margin: it is
// what a window is sized from before it is shown. RED on the old code for the
// same reason as above.
TEST(StealthClientToWindowMargin, AMaximizedWindowHasOneClientArea)
{
  const Declared declared;
  const gfx::StealthWindowFrame& f = kRetailFrames[1].mFrame;
  const LayoutDeviceIntMargin maximized =
      gfx::StealthDeclaredMaximizedClientToWindowMargin(f, false);
  const LayoutDeviceIntRect bounds(-9, -9, 1938, 1050);

  ListenerSizeRecorder listener;
  RefPtr<nsIWidget> window = nsIWidget::CreateHeadlessWidget();
  ASSERT_TRUE(window);
  window->SetWidgetListener(&listener);
  ASSERT_TRUE(NS_SUCCEEDED(window->Create(nullptr, bounds, widget::InitData())));
  // Not shown, so the size mode alone changes: the size is given as a maximized
  // window is.
  window->SetSizeMode(nsSizeMode_Maximized);
  window->Resize(DesktopSize(bounds.Width(), bounds.Height()), false);

  const LayoutDeviceIntSize client =
      widget::StealthClientSizeWithin(bounds.Size(), maximized);
  EXPECT_EQ(client, LayoutDeviceIntSize(1920, 1003));
  ASSERT_TRUE(listener.mSize.isSome());
  EXPECT_EQ(*listener.mSize, client);
  EXPECT_EQ(window->GetClientSize(), client);
  EXPECT_EQ(window->GetClientBounds(),
            LayoutDeviceIntRect(bounds.X() + maximized.left,
                                bounds.Y() + maximized.top, client.width,
                                client.height));
  EXPECT_EQ(window->GetClientOffset(),
            LayoutDeviceIntPoint(maximized.left, maximized.top));
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            gfx::StealthDeclaredClientToWindowMargin(f, false));
  window->SetWidgetListener(nullptr);
}

// With the engine off the window is stock Firefox's: the client area is the
// bounds at offset 0 and the margin is empty.
TEST(StealthClientToWindowMargin, TheEngineOffLeavesMozillasClientArea)
{
  for (const char* pref : kPrefs) {
    Preferences::ClearUser(pref);
  }
  const LayoutDeviceIntRect bounds(40, 30, 643, 597);
  ListenerSizeRecorder listener;
  RefPtr<nsIWidget> window = nsIWidget::CreateHeadlessWidget();
  ASSERT_TRUE(window);
  window->SetWidgetListener(&listener);
  ASSERT_TRUE(NS_SUCCEEDED(window->Create(nullptr, bounds, widget::InitData())));
  window->Resize(DesktopSize(bounds.Width(), bounds.Height()), false);

  ASSERT_TRUE(listener.mSize.isSome());
  EXPECT_EQ(*listener.mSize, bounds.Size());
  EXPECT_EQ(window->GetClientBounds(), bounds);
  EXPECT_EQ(window->GetClientOffset(), LayoutDeviceIntPoint(0, 0));
  EXPECT_EQ(window->NormalSizeModeClientToWindowMargin(),
            LayoutDeviceIntMargin());
  window->SetWidgetListener(nullptr);
}
