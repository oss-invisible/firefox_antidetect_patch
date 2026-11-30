/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// The window that window.open(url, '', 'width=500,height=400') makes, from
// Mozilla's sizing arithmetic (browser-init.js, SizeShell, SizeOpenedWindow,
// SizeShellToWithLimit) run on the declared frame and screen
// (gfx::StealthPopupWindowSize). The expected values are the cells measured on
// retail Firefox 159.0 on Windows 11 build 26100 at the four persona scales:
// the outer window in device pixels, the content of the window in device
// pixels, and the innerWidth x innerHeight the page reads.

#include <iterator>

#include "StealthDeclarationGate.h"
#include "Units.h"
#include "gtest/gtest.h"

using namespace mozilla;

namespace {

// The declared window frame of the four scales, device pixels (the same
// retail captures as TestStealthWindowGeometry.cpp: border, maximized UI, popup
// UI, popup client top).
struct Scale {
  float mScale;
  gfx::StealthWindowFrame mFrame;
  // screen.availWidth x availHeight, CSS pixels: the panel less the taskbar,
  // which is 48 CSS pixels at every scale (60, 72 and 96 device pixels at 1.25,
  // 1.5 and 2). A 1920x1080 panel at 1, 1.25 and 1.5 (CSS screens 1920x1080,
  // 1536x864, 1280x720), a 1600x1200 DEVICE panel at 2 (the CSS screen is
  // 800x600). The fresh profile's attribute depends on it; where the window
  // fits the work area the popup cells do not.
  CSSIntSize mAvail;
};

const Scale kScales[] = {
    {1.0f, {8, 85, 72, 31}, CSSIntSize(1920, 1032)},
    {1.25f, {9, 106, 89, 38}, CSSIntSize(1536, 816)},
    {1.5f, {11, 109, 106, 45}, CSSIntSize(1280, 672)},
    {2.0f, {13, 146, 140, 58}, CSSIntSize(800, 552)},
};

// The sizing input of a scale: the non-client area is the declared margin of a
// window without a custom titlebar, the toolbar is what the popup UI has below
// the client top (the height only).
gfx::StealthPopupSizingInput InputOf(const Scale& aScale,
                                     const CSSIntSize& aSpec) {
  const LayoutDeviceIntMargin margin =
      gfx::StealthDeclaredClientToWindowMargin(aScale.mFrame, false);
  gfx::StealthPopupSizingInput input;
  input.mScale = aScale.mScale;
  input.mAvailCss = aScale.mAvail;
  input.mNonClient =
      LayoutDeviceIntSize(margin.LeftRight(), margin.TopBottom());
  input.mToolbar = LayoutDeviceIntSize(
      0, aScale.mFrame.mPopupUi - aScale.mFrame.mPopupClientTop);
  input.mSpec = aSpec;
  return input;
}

CSSIntSize FreshSpecOf(const Scale& aScale) {
  const gfx::StealthPopupSizingInput input = InputOf(aScale, CSSIntSize());
  return gfx::StealthFreshPopupSpec(
      gfx::StealthFreshProfileSize(aScale.mAvail).mSize, input.mNonClient,
      aScale.mScale);
}

gfx::StealthPopupAsk Ask(int32_t aWidth, int32_t aHeight) {
  gfx::StealthPopupAsk ask;
  ask.mWidth = Some(aWidth);
  ask.mHeight = Some(aHeight);
  return ask;
}

LayoutDeviceIntSize InnerOf(const gfx::StealthPopupSizing& aSizing,
                            float aScale) {
  return LayoutDeviceIntSize(
      gfx::StealthCssOfDevice(aSizing.mContent.width, aScale),
      gfx::StealthCssOfDevice(aSizing.mContent.height, aScale));
}

}  // namespace

// browser-init.js:129-135 on the declared work area: the attribute is the
// double min(0.9 * avail, target), read as an integer, and the window is
// maximized only below both targets.
TEST(StealthPopupSizing, TheFreshProfileSizeIsBrowserInitsRule)
{
  const gfx::StealthFreshProfile at100 =
      gfx::StealthFreshProfileSize(CSSIntSize(1920, 1032));
  EXPECT_EQ(at100.mSize, CSSIntSize(1280, 928));
  EXPECT_FALSE(at100.mMaximized);

  // 125%: the width is capped at 1280 and the height is 0.9 * 816 = 734.4.
  const gfx::StealthFreshProfile at125 =
      gfx::StealthFreshProfileSize(CSSIntSize(1536, 816));
  EXPECT_EQ(at125.mSize, CSSIntSize(1280, 734));
  EXPECT_FALSE(at125.mMaximized);

  // 150% and 200%: both attributes are below their targets, the window is
  // maximized.
  const gfx::StealthFreshProfile at150 =
      gfx::StealthFreshProfileSize(CSSIntSize(1280, 672));
  EXPECT_EQ(at150.mSize, CSSIntSize(1152, 604));
  EXPECT_TRUE(at150.mMaximized);
  const gfx::StealthFreshProfile at200 =
      gfx::StealthFreshProfileSize(CSSIntSize(800, 552));
  EXPECT_EQ(at200.mSize, CSSIntSize(720, 496));
  EXPECT_TRUE(at200.mMaximized);

  // A work area that is large in both directions keeps the targets exactly.
  const gfx::StealthFreshProfile large =
      gfx::StealthFreshProfileSize(CSSIntSize(3840, 2100));
  EXPECT_EQ(large.mSize, CSSIntSize(1280, 1040));
  EXPECT_FALSE(large.mMaximized);
}

// R(NC / scale) added to the attribute, on each axis.
TEST(StealthPopupSizing, TheFreshWindowSpecIsTheAttributePlusTheRoundedFrame)
{
  EXPECT_EQ(FreshSpecOf(kScales[0]), CSSIntSize(1296, 967));
  EXPECT_EQ(FreshSpecOf(kScales[1]), CSSIntSize(1294, 772));
  EXPECT_EQ(FreshSpecOf(kScales[2]), CSSIntSize(1167, 641));
  EXPECT_EQ(FreshSpecOf(kScales[3]), CSSIntSize(733, 532));
}

// R(d * apd / 60), apd = 60 / scale: what a page reads of a device size.
TEST(StealthPopupSizing, TheCssOfADeviceSizeIsRoundedHalfUp)
{
  EXPECT_EQ(gfx::StealthCssOfDevice(643, 1.25f), 514);
  EXPECT_EQ(gfx::StealthCssOfDevice(597, 1.25f), 478);
  EXPECT_EQ(gfx::StealthCssOfDevice(771, 1.5f), 514);
  EXPECT_EQ(gfx::StealthCssOfDevice(799, 2.0f), 400);  // 399.5 rounds up
  EXPECT_EQ(gfx::StealthCssOfDevice(1000, 2.0f), 500);
}

// A profile that stored nothing, window.open('', '', 'width=500,height=400') at
// each scale (round 5 and the later rounds of the window-geometry captures).
TEST(StealthPopupSizing, AFreshProfilesPopupIsTheMeasuredWindowAtTheFourScales)
{
  struct Cell {
    LayoutDeviceIntSize mWindow;
    LayoutDeviceIntSize mContent;
    LayoutDeviceIntSize mInner;
  };
  const Cell expected[] = {
      // 1920x1080 at 100%: 516x480, inner 500x400.
      {LayoutDeviceIntSize(516, 480), LayoutDeviceIntSize(500, 400),
       LayoutDeviceIntSize(500, 400)},
      // 125%: 643x597, the content is 499 device pixels tall, inner 500x399.
      {LayoutDeviceIntSize(643, 597), LayoutDeviceIntSize(625, 499),
       LayoutDeviceIntSize(500, 399)},
      // 150%: 771x717, the content is 749 device pixels wide, inner 499x400.
      {LayoutDeviceIntSize(771, 717), LayoutDeviceIntSize(749, 600),
       LayoutDeviceIntSize(499, 400)},
      // 200%: 1026x952, the content is 799 device pixels tall (399.5 CSS),
      // inner 500x400.
      {LayoutDeviceIntSize(1026, 952), LayoutDeviceIntSize(1000, 799),
       LayoutDeviceIntSize(500, 400)},
  };
  for (size_t i = 0; i < std::size(kScales); i++) {
    SCOPED_TRACE(kScales[i].mScale);
    const gfx::StealthPopupSizing sizing = gfx::StealthPopupWindowSize(
        InputOf(kScales[i], FreshSpecOf(kScales[i])), Ask(500, 400));
    EXPECT_EQ(sizing.mWindow, expected[i].mWindow);
    EXPECT_EQ(sizing.mContent, expected[i].mContent);
    EXPECT_EQ(InnerOf(sizing, kScales[i].mScale), expected[i].mInner);
  }
}

// A profile that stored the window: the spec is the stored outer size, in CSS
// pixels, and the window that opens from it is the measured one. 125%, outer
// height 700 and 702 (the width of the stored window is the one the cells
// need, 1292).
TEST(StealthPopupSizing, AStoredWindowsPopupIsTheMeasuredWindowAtScale125)
{
  const gfx::StealthPopupSizing at700 = gfx::StealthPopupWindowSize(
      InputOf(kScales[1], CSSIntSize(1292, 700)), Ask(500, 400));
  EXPECT_EQ(at700.mWindow, LayoutDeviceIntSize(642, 597));
  EXPECT_EQ(InnerOf(at700, 1.25f), LayoutDeviceIntSize(499, 399));

  const gfx::StealthPopupSizing at702 = gfx::StealthPopupWindowSize(
      InputOf(kScales[1], CSSIntSize(1292, 702)), Ask(500, 400));
  EXPECT_EQ(at702.mWindow, LayoutDeviceIntSize(642, 598));
  EXPECT_EQ(InnerOf(at702, 1.25f), LayoutDeviceIntSize(499, 400));
}

// One axis asked: the window on that axis is R((A + ch) * scale), the other
// axis keeps the window it was born with. ch is the chrome in CSS pixels of the
// asked axis.
TEST(StealthPopupSizing, AskingOneAxisSizesThatAxisAndLeavesTheOther)
{
  const gfx::StealthPopupSizingInput input =
      InputOf(kScales[0], FreshSpecOf(kScales[0]));
  gfx::StealthPopupAsk width;
  width.mWidth = Some(500);
  const gfx::StealthPopupSizing w = gfx::StealthPopupWindowSize(input, width);
  EXPECT_EQ(w.mWindow, LayoutDeviceIntSize(516, 967));  // 500 + 16, born height
  EXPECT_EQ(w.mContent.width, 500);

  gfx::StealthPopupAsk height;
  height.mHeight = Some(400);
  const gfx::StealthPopupSizing h = gfx::StealthPopupWindowSize(input, height);
  EXPECT_EQ(h.mWindow, LayoutDeviceIntSize(1296, 480));  // born width, 400 + 80
  EXPECT_EQ(h.mContent.height, 400);
}

TEST(StealthPopupSizing, AskingNothingLeavesTheBornWindow)
{
  const gfx::StealthPopupSizing sizing = gfx::StealthPopupWindowSize(
      InputOf(kScales[0], FreshSpecOf(kScales[0])), gfx::StealthPopupAsk());
  EXPECT_EQ(sizing.mWindow, LayoutDeviceIntSize(1296, 967));
  EXPECT_EQ(sizing.mContent, LayoutDeviceIntSize(1280, 887));
}

// SizeOpenedWindow: a size the page gave is at least 100 CSS pixels, and the
// window is never larger than the work area.
TEST(StealthPopupSizing, TheAskedSizeIsAtLeast100AndTheWindowAtMostTheWorkArea)
{
  const gfx::StealthPopupSizingInput input =
      InputOf(kScales[0], FreshSpecOf(kScales[0]));
  const gfx::StealthPopupSizing tiny =
      gfx::StealthPopupWindowSize(input, Ask(10, 20));
  EXPECT_EQ(tiny.mContent, LayoutDeviceIntSize(100, 100));
  EXPECT_EQ(tiny.mWindow, LayoutDeviceIntSize(116, 180));

  const gfx::StealthPopupSizing large =
      gfx::StealthPopupWindowSize(input, Ask(5000, 5000));
  EXPECT_EQ(large.mWindow, LayoutDeviceIntSize(1920, 1032));
}
