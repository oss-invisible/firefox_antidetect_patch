/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <string>

#include "JugglerNetLife.h"
#include "gtest/gtest.h"

// The transitions of juggler/tests/every_announced_request_ends_once.test.mjs, on the life cycle of the tap. What a
// channel is told and what its listener answers is the adapter's, not tested here.

using mozilla::Maybe;
using mozilla::juggler::NetChannelKey;
using mozilla::juggler::NetLife;
using mozilla::juggler::NetLifeSink;
using mozilla::juggler::NetQuiet;
using mozilla::juggler::NetRedirect;
using mozilla::juggler::NetWatch;
using mozilla::juggler::NetWatchFor;
using mozilla::juggler::NetWhich;

namespace {

// Writes down what the request asks of its adapter.
class SinkLog final : public NetLifeSink {
 public:
  void SayRequest() override { mText.AppendLiteral("request;"); }
  void SayResponse(bool aFromCache, const Maybe<uint32_t>& aStatus, const char* aStatusText) override {
    mText.AppendLiteral("response");
    if (aStatus) {
      mText.Append(' ');
      mText.AppendInt(*aStatus);
      mText.Append(' ');
      mText.Append(aStatusText);
    }
    mText.Append(';');
  }
  void SayFinished(bool aResponseSaid) override {
    mText.Append(aResponseSaid ? "finished;" : "finished at 0;");
  }
  void SayFailed(nsresult aStatus) override {
    mText.AppendLiteral("failed ");
    mText.AppendInt(static_cast<uint32_t>(aStatus), 16);
    mText.Append(';');
  }
  void StoreBody() override { mText.AppendLiteral("body;"); }
  void LetGo() override { mText.AppendLiteral("let go;"); }
  void Ended() override { mText.AppendLiteral("ended;"); }

  // What was written since the last call.
  std::string Take() {
    std::string text(mText.get());
    mText.Truncate();
    return text;
  }

  nsCString mText;
};

int sChannels[8];

NetChannelKey Http(int aId) { return NetChannelKey{&sChannels[aId], static_cast<uint64_t>(aId), true}; }
// A channel that is not HTTP: it has no id.
NetChannelKey Other(int aObject) { return NetChannelKey{&sChannels[aObject], 0, false}; }

// A request whose start was told.
struct StartedRequest {
  SinkLog mLog;
  NetLife mLife{mLog, Http(1)};
  StartedRequest() {
    mLife.SayRequest();
    mLog.Take();
  }
  void Stop(const NetChannelKey& aChannel, nsresult aStatus) { mLife.Stopped(mLife.Which(aChannel), aStatus); }
};

const char* const kAbortedEnd = "failed 804b0002;ended;let go;";

}  // namespace

TEST(JugglerNetLife, ARequestIsSaidThenItsResponseThenItsEnd)
{
  SinkLog log;
  NetLife life(log, Http(1));
  EXPECT_STREQ("1", life.RequestId().get());
  EXPECT_TRUE(life.RedirectedFrom().IsEmpty());
  life.SayRequest();
  life.SayResponse(false);
  life.SayResponse(false);
  life.Stopped(life.Which(Http(1)), NS_OK);
  EXPECT_EQ("request;response;body;finished;ended;let go;", log.Take());
}

TEST(JugglerNetLife, AStopWithNoStartNorDataSaysAllThree)
{
  SinkLog log;
  NetLife life(log, Http(1));
  life.Stopped(life.Which(Http(1)), NS_OK);
  EXPECT_EQ("request;response;body;finished;ended;let go;", log.Take());
}

TEST(JugglerNetLife, S1TheChannelARedirectArrivesOnDiesBeforeItIsAdopted)
{
  StartedRequest request;
  EXPECT_EQ(NetRedirect::Expected, request.mLife.Redirect(Http(2), false, false));
  EXPECT_EQ(NetWhich::Hop, request.mLife.Which(Http(2)));
  request.Stop(Http(2), NS_BINDING_ABORTED);
  EXPECT_EQ(kAbortedEnd, request.mLog.Take());
}

TEST(JugglerNetLife, S2ARedirectToAChannelThatIsNotHttpFinishesAtItsCleanStop)
{
  StartedRequest request;
  EXPECT_EQ(NetRedirect::Followed, request.mLife.Redirect(Other(2), false, false));
  EXPECT_EQ(NetWhich::Hop, request.mLife.Which(Other(2)));
  request.Stop(Other(2), NS_OK);
  EXPECT_EQ("finished at 0;ended;let go;", request.mLog.Take());
}

TEST(JugglerNetLife, S2bARedirectToAChannelThatIsNotHttpThatFails)
{
  StartedRequest request;
  request.mLife.Redirect(Other(2), false, false);
  request.Stop(Other(2), NS_ERROR_NET_RESET);
  EXPECT_EQ("failed 804b0014;ended;let go;", request.mLog.Take());
}

TEST(JugglerNetLife, S2cAChannelItsListenerRefusedEndsTheRequestOnce)
{
  StartedRequest request;
  request.mLife.Redirect(Other(2), false, false);
  // Forwarded as the hop's; the listener's refusal cancels it.
  EXPECT_EQ(NetWhich::Hop, request.mLife.Which(Other(2)));
  request.Stop(Other(2), NS_BINDING_ABORTED);
  request.Stop(Other(2), NS_BINDING_ABORTED);
  EXPECT_EQ("failed 804b0002;ended;let go;let go;", request.mLog.Take());
}

TEST(JugglerNetLife, S2dThePageGoesAndTheChannelThatIsNotHttpIsStillToldApart)
{
  StartedRequest request;
  request.mLife.Redirect(Other(2), false, false);
  request.mLife.EndWithPage();
  EXPECT_EQ("ended;", request.mLog.Take());
  // It holds no object after the end: any channel that is not HTTP is the hop.
  EXPECT_EQ(NetWhich::Hop, request.mLife.Which(Other(3)));
  EXPECT_EQ(NetWhich::Current, request.mLife.Which(Http(1)));
  request.Stop(Other(2), NS_BINDING_ABORTED);
  EXPECT_EQ("let go;", request.mLog.Take());
}

TEST(JugglerNetLife, AfterTheEndAChannelThatIsNotHttpIsForeignWithoutSuchARedirect)
{
  StartedRequest request;
  request.mLife.EndWithPage();
  EXPECT_EQ(NetWhich::Foreign, request.mLife.Which(Other(2)));
  request.mLog.Take();
  request.Stop(Other(2), NS_OK);
  EXPECT_EQ("", request.mLog.Take());
}

TEST(JugglerNetLife, S3TheReplacedChannelIsStoppedBeforeTheReplacementStarts)
{
  StartedRequest request;
  EXPECT_EQ(NetRedirect::Replaced, request.mLife.Redirect(Http(3), true, false));
  EXPECT_EQ(NetWhich::Current, request.mLife.Which(Http(3)));
  EXPECT_EQ(NetWhich::Replaced, request.mLife.Which(Http(1)));
  request.Stop(Http(1), NS_BINDING_ABORTED);
  EXPECT_EQ("failed 804b0002;ended;", request.mLog.Take());
}

TEST(JugglerNetLife, S3bTheReplacementStartedAndTheReplacedStopEndsNothing)
{
  StartedRequest request;
  request.mLife.Redirect(Http(3), true, false);
  EXPECT_FALSE(request.mLife.ReplacementStarted());
  request.Stop(Http(1), NS_BINDING_ABORTED);
  EXPECT_EQ("", request.mLog.Take());
  request.Stop(Http(3), NS_OK);
  EXPECT_EQ("response;body;finished;ended;let go;", request.mLog.Take());
}

TEST(JugglerNetLife, S4AResponseSaidOnAReplacedChannelEndsAt0)
{
  StartedRequest request;
  request.mLife.SayResponse(false);
  request.mLife.Redirect(Http(3), true, false);
  request.mLife.ReplacementStarted();
  request.mLog.Take();
  request.Stop(Http(3), NS_OK);
  EXPECT_EQ("body;finished at 0;ended;let go;", request.mLog.Take());
}

TEST(JugglerNetLife, AnAnnouncedRequestEndsOnce)
{
  StartedRequest request;
  request.Stop(Http(1), NS_OK);
  request.mLog.Take();
  request.Stop(Http(1), NS_OK);
  request.Stop(Http(1), NS_BINDING_ABORTED);
  request.mLife.EndWithPage();
  request.mLife.SayResponse(false);
  EXPECT_EQ("let go;let go;", request.mLog.Take());
}

TEST(JugglerNetLife, AHopEndsTheRequestItLeftAndNoLaterStopEndsItAgain)
{
  StartedRequest request;
  request.mLife.SayResponse(false);
  request.mLife.Redirect(Http(2), false, false);
  request.mLog.Take();
  SinkLog nextLog;
  NetLife next(nextLog, Http(2));
  next.Follow(request.mLife);
  EXPECT_EQ("finished;ended;", request.mLog.Take());
  EXPECT_STREQ("2-redirect1", next.RequestId().get());
  EXPECT_STREQ("1", next.RedirectedFrom().get());
  request.Stop(Http(1), NS_OK);
  request.Stop(Http(2), NS_OK);
  EXPECT_EQ("let go;let go;", request.mLog.Take());
  EXPECT_EQ("", nextLog.Take());

  next.SayResponse(false);
  next.Redirect(Http(3), false, false);
  SinkLog lastLog;
  NetLife last(lastLog, Http(3));
  last.Follow(next);
  EXPECT_STREQ("3-redirect2", last.RequestId().get());
  EXPECT_STREQ("2-redirect1", last.RedirectedFrom().get());
}

TEST(JugglerNetLife, AHopWithNoResponseSaysNoEnd)
{
  StartedRequest request;
  request.mLife.Redirect(Http(2), false, false);
  SinkLog nextLog;
  NetLife next(nextLog, Http(2));
  next.Follow(request.mLife);
  EXPECT_EQ("ended;", request.mLog.Take());
}

TEST(JugglerNetLife, AnUpgradeToHttpsSaysA307AndItsHopFinishes)
{
  StartedRequest request;
  EXPECT_EQ(NetRedirect::Expected, request.mLife.Redirect(Http(2), false, true));
  EXPECT_EQ("response 307 Temporary Redirect;", request.mLog.Take());
  SinkLog nextLog;
  NetLife next(nextLog, Http(2));
  next.Follow(request.mLife);
  EXPECT_EQ("finished;ended;", request.mLog.Take());
}

TEST(JugglerNetLife, ARequestWhoseStartWasNeverToldDoesNotEnd)
{
  SinkLog log;
  NetLife life(log, Http(1));
  life.Stopped(life.Which(Http(1)), NS_BINDING_ABORTED);
  EXPECT_EQ("ended;let go;", log.Take());
}

TEST(JugglerNetLife, AForeignChannelDoesNotEndTheRequest)
{
  StartedRequest request;
  EXPECT_EQ(NetWhich::Foreign, request.mLife.Which(Http(7)));
  request.Stop(Http(7), NS_OK);
  EXPECT_EQ("", request.mLog.Take());
}

TEST(JugglerNetLife, AServiceWorkerIsAskedOnceThenTheRequestIsSaidAndReset)
{
  SinkLog log;
  NetLife life(log, Http(1));
  life.ServiceWorkerTakes();
  EXPECT_TRUE(life.Intercepted(true));
  EXPECT_EQ("", log.Take());
  EXPECT_FALSE(life.Intercepted(true));
  EXPECT_EQ("request;", log.Take());
  EXPECT_EQ(NetRedirect::Replaced, life.Redirect(Http(3), true, false));
  EXPECT_TRUE(life.ReplacementStarted());
  EXPECT_FALSE(life.ReplacementStarted());
}

TEST(JugglerNetLife, ARefusedSynthesizedAnswerIsSaidBeforeTheFailure)
{
  StartedRequest request;
  request.mLife.ServiceWorkerAnswered(1);
  EXPECT_TRUE(request.mLife.FromServiceWorker());
  request.Stop(Http(1), NS_ERROR_NET_ERROR_RESPONSE);
  EXPECT_EQ(0u, request.mLog.Take().rfind("response;failed ", 0));

  StartedRequest plain;
  plain.mLife.ServiceWorkerAnswered(2);
  EXPECT_FALSE(plain.mLife.FromServiceWorker());
  plain.Stop(Http(1), NS_ERROR_NET_ERROR_RESPONSE);
  EXPECT_EQ(0u, plain.mLog.Take().rfind("failed ", 0));
}

TEST(JugglerNetLife, EveryChannelOfTheTapGetsTheCallbacksSessionOrNot)
{
  // shadow, JavaScript road, session, events, document
  // The challenge of a proxy (407) comes to channels of no page too.
  EXPECT_EQ(NetWatch::Callbacks, NetWatchFor(false, false, false, false, false));
  EXPECT_EQ(NetWatch::Callbacks, NetWatchFor(false, false, false, true, true));
  EXPECT_EQ(NetWatch::Record, NetWatchFor(false, false, true, true, false));
  EXPECT_EQ(NetWatch::None, NetWatchFor(false, true, true, true, true));
  EXPECT_EQ(NetWatch::None, NetWatchFor(false, true, false, false, false));
  // In shadow mode JavaScript has its callbacks on every channel, and the tap records what JavaScript records.
  EXPECT_EQ(NetWatch::None, NetWatchFor(true, false, false, false, false));
  EXPECT_EQ(NetWatch::Record, NetWatchFor(true, false, true, false, false));
}

TEST(JugglerNetLife, ASessionThatDoesNotListenRecordsOnlyDocuments)
{
  EXPECT_EQ(NetWatch::Callbacks, NetWatchFor(false, false, true, false, false));
  EXPECT_EQ(NetWatch::Record, NetWatchFor(false, false, true, false, true));
}

namespace {

// A request said late: what was remembered of it is replayed on the life of a new channel object.
struct LateRequest {
  SinkLog mLog;
  NetLife mLife{mLog, Http(1)};
  std::string Say(const NetQuiet& aQuiet) {
    mLife.Replay(aQuiet);
    return mLog.Take();
  }
  std::string Stop(nsresult aStatus) {
    mLife.Stopped(mLife.Which(Http(1)), aStatus);
    return mLog.Take();
  }
};

}  // namespace

TEST(JugglerNetLife, ARequestOnItsWayIsSaidLateAndEndsAsAnyOther)
{
  LateRequest request;
  EXPECT_EQ("request;", request.Say(NetQuiet(1)));
  EXPECT_EQ("response;body;finished;ended;let go;", request.Stop(NS_OK));
}

TEST(JugglerNetLife, AResponseThatCameBeforeAnybodyListenedIsSaidOnce)
{
  LateRequest request;
  NetQuiet quiet(1);
  quiet.Responded(false);
  EXPECT_EQ("request;response;", request.Say(quiet));
  request.mLife.SayResponse(false);
  EXPECT_EQ("body;finished;ended;let go;", request.Stop(NS_OK));
}

TEST(JugglerNetLife, ARequestThatEndedBeforeAnybodyListenedIsSaidWhole)
{
  NetQuiet finished(1);
  finished.Responded(false);
  finished.Stopped(NS_OK);
  EXPECT_EQ("request;response;body;finished;ended;let go;", LateRequest().Say(finished));

  NetQuiet failed(1);
  failed.Stopped(NS_BINDING_ABORTED);
  EXPECT_EQ(std::string("request;") + kAbortedEnd, LateRequest().Say(failed));
}

TEST(JugglerNetLife, AChainThatRedirectedBeforeAnybodyListenedKeepsItsNames)
{
  NetQuiet first(1);
  first.Responded(false);
  NetQuiet second = first.Hop(1);
  EXPECT_STREQ("1", first.mRequestId.get());
  EXPECT_STREQ("1-redirect1", second.mRequestId.get());
  EXPECT_STREQ("1", second.mRedirectedFrom.get());
  NetQuiet third = second.Hop(1);
  EXPECT_STREQ("1-redirect2", third.mRequestId.get());
  EXPECT_STREQ("1-redirect1", third.mRedirectedFrom.get());

  EXPECT_EQ("request;response;finished;ended;", LateRequest().Say(first));
  LateRequest last;
  EXPECT_EQ("request;", last.Say(third));
  EXPECT_STREQ("1-redirect2", last.mLife.RequestId().get());
  EXPECT_STREQ("1-redirect1", last.mLife.RedirectedFrom().get());
}

TEST(JugglerNetLife, AnUpgradeThatNobodyHeardOfSaysItsA307Late)
{
  NetQuiet first(1);
  first.mUpgraded = true;
  (void)first.Hop(1);
  EXPECT_EQ("request;response 307 Temporary Redirect;finished;ended;", LateRequest().Say(first));
}

TEST(JugglerNetLife, AnInternalRedirectForgetsTheAnswerOfTheChannelItReplaces)
{
  NetQuiet quiet(1);
  quiet.Responded(true);
  quiet.Replaced();
  EXPECT_EQ("request;", LateRequest().Say(quiet));
}

TEST(JugglerNetLife, ARouteTakesOnlyARequestOfWhichNothingWasSaid)
{
  SinkLog log;
  NetLife life(log, Http(1));
  EXPECT_TRUE(life.CanBeHandedOver());
  life.SayRequest();
  EXPECT_FALSE(life.CanBeHandedOver());

  // A redirect led here: the client heard of its chain.
  StartedRequest request;
  EXPECT_EQ(NetRedirect::Expected, request.mLife.Redirect(Http(2), false, false));
  SinkLog nextLog;
  NetLife next(nextLog, Http(2));
  next.Follow(request.mLife);
  EXPECT_FALSE(next.CanBeHandedOver());
}
