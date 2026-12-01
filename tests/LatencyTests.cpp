#include "LatencyTests.h"

#include "BypassTestSupport.h"
#include "JucePath.h"
#include "ProcessorTestSupport.h"
#include "RealtimeAudit.h"
#include "TemporaryDirectory.h"
#include "TestNumeric.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iostream>
#include <thread>
#include <vector>

namespace {

using namespace onda::plugin;

class LatencyListener final : public juce::AudioProcessorListener {
public:
  explicit LatencyListener(Processor &processor) : processor_(processor) {
    processor_.addListener(this);
  }
  ~LatencyListener() override { processor_.removeListener(this); }

  void audioProcessorParameterChanged(juce::AudioProcessor *, int,
                                      float) override {}
  void audioProcessorChanged(juce::AudioProcessor *,
                             const ChangeDetails &details) override {
    if (details.parameterInfoChanged) {
      ++parameterInfoNotifications;
      latencyAtParamInfo = processor_.getLatencySamples();
    }
    if (!details.latencyChanged)
      return;
    ++notifications;
    onMessageThread =
        onMessageThread &&
        juce::MessageManager::getInstance()->isThisTheMessageThread();
    observedLatency = processor_.getLatencySamples();
    observedHistory.push_back(observedLatency);
    slot0NameAtLatency = processor_.getParameters()[0]->getName(64);
  }

  int notifications{};
  int parameterInfoNotifications{};
  int observedLatency{-1};
  int latencyAtParamInfo{-1};
  juce::String slot0NameAtLatency;
  std::vector<int> observedHistory;
  bool onMessageThread{true};

private:
  Processor &processor_;
};

juce::String latencyProgram(const juce::String &latencyLine) {
  juce::String source;
  if (latencyLine.isNotEmpty())
    source += latencyLine + "\n";
  source += "outs { out1 }\n"
            "event note_on(id: i32, channel: i32, key: i32, velocity: f32) {}\n"
            "event note_off(id: i32, channel: i32, key: i32, velocity: f32) {}\n"
            "sample { out1 = 0.25 }\n";
  return source;
}

bool check(const bool condition, const char *message) {
  if (condition)
    return true;
  std::cerr << message << '\n';
  return false;
}

} // namespace

bool exerciseLatencyReporting() {
  const juce::File root{pathToJuce(testTemporaryRoot() / "latency-tests")};
  if (!check(root.createDirectory().wasOk(),
             "Could not create latency test directory"))
    return false;

  const auto zeroSource = root.getChildFile("zero.onda");
  const auto staticSource = root.getChildFile("static.onda");
  const auto rateSource = root.getChildFile("rate.onda");
  const auto blockSource = root.getChildFile("block.onda");
  const auto brokenSource = root.getChildFile("broken.onda");
  const auto overflowSource = root.getChildFile("overflow.onda");
  const auto hugeEffectSource = root.getChildFile("huge-effect.onda");

  if (!zeroSource.replaceWithText(latencyProgram({})) ||
      !staticSource.replaceWithText(latencyProgram("latency 64")) ||
      !rateSource.replaceWithText(
          latencyProgram("latency i32(HOST_SR * 0.01)")) ||
      !blockSource.replaceWithText(latencyProgram("latency BLOCK_SIZE / 2")) ||
      !brokenSource.replaceWithText("latency not_a_valid_expr\n") ||
      !overflowSource.replaceWithText(latencyProgram("latency 3000000000")) ||
      !hugeEffectSource.replaceWithText(latencyProgram("latency 100000000"))) {
    std::cerr << "Could not write latency test fixtures\n";
    return false;
  }

  for (const auto product : {Product::effect, Product::instrument}) {
    // Reject latencies outside JUCE's signed 32-bit range on both products.
    const auto overflow = PreparedEngine::build(
        pathFromJuce(overflowSource.getFullPathName()), product, 48'000.0, 64);
    if (!check(!overflow.engine && !overflow.diagnostic.empty(),
               "Latency exceeding INT_MAX must be rejected"))
      return false;

    // Effects cap latency at the 64 MiB dry bypass delay budget; instruments
    // have silent bypass and accept larger signed 32-bit latencies.
    const auto huge = PreparedEngine::build(
        pathFromJuce(hugeEffectSource.getFullPathName()), product, 48'000.0,
        64);
    if constexpr (pluginPassthroughChannels > 0) {
      if (product == Product::effect) {
        if (!check(!huge.engine && !huge.diagnostic.empty(),
                   "Effect latency exceeding bypass delay limit must fail"))
          return false;
      } else {
        if (!check(huge.engine != nullptr &&
                       huge.engine->latencySamples() == 100'000'000,
                   "Instrument must accept large signed 32-bit latency"))
          return false;
      }
    } else if (!check(huge.engine != nullptr &&
                          huge.engine->latencySamples() == 100'000'000,
                      "Zero-passthrough effect must accept large latency")) {
      return false;
    }

    Processor processor(product);
    LatencyListener listener(processor);
    if (!check(processor.getLatencySamples() == 0,
               "Unloaded processor must report zero latency"))
      return false;

    // Omitted latency reports zero with no spurious notifications.
    processor.loadFile(zeroSource, false);
    processor.prepareToPlay(48'000.0, 64);
    test::service(processor);
    if (!check(processor.workerStatus().active &&
                   processor.workerStatus().latencySamples == 0 &&
                   processor.getLatencySamples() == 0 &&
                   listener.notifications == 0,
               "Omitted latency must stay zero without spurious updates"))
      return false;

    // Parameterless program with static latency still notifies the host.
    processor.loadFile(staticSource, false);
    if (!check(test::waitUntil(
                   [&] {
                     test::service(processor);
                     return processor.workerStatus().latencySamples == 64 &&
                            processor.getLatencySamples() == 64;
                   },
                   test::yieldToWorker),
               "Static latency was not published asynchronously"))
      return false;
    if (!check(listener.notifications == 1 && listener.observedLatency == 64 &&
                   listener.onMessageThread,
               "Static latency did not notify listener on message thread"))
      return false;

    // Sample-rate-dependent latency updates synchronously in prepareToPlay.
    processor.loadFile(rateSource, false);
    processor.prepareToPlay(48'000.0, 64);
    if (!check(processor.getLatencySamples() == 480 &&
                   processor.workerStatus().latencySamples == 480,
               "48 kHz latency mismatch"))
      return false;
    const auto notificationsAt48k = listener.notifications;
    processor.prepareToPlay(96'000.0, 64);
    if (!check(processor.getLatencySamples() == 960 &&
                   listener.notifications == notificationsAt48k + 1 &&
                   listener.observedLatency == 960,
               "96 kHz re-specialization did not update latency"))
      return false;

    // Re-preparing with identical configuration must not emit duplicate events.
    processor.prepareToPlay(96'000.0, 64);
    test::service(processor);
    if (!check(listener.notifications == notificationsAt48k + 1,
               "Unchanged prepareToPlay emitted duplicate latency change"))
      return false;

    // Block-size-dependent latency updates when preferred block size changes.
    processor.loadFile(blockSource, false);
    processor.prepareToPlay(48'000.0, 64);
    if (!check(processor.getLatencySamples() == 32,
               "Block-size latency mismatch at 64 samples"))
      return false;
    if (!check(processor.setPreferredBlockSize(16),
               "Could not set preferred block size"))
      return false;
    if (!check(test::waitUntil(
                   [&] {
                     test::service(processor);
                     return processor.workerStatus().blockSize == 16 &&
                            processor.getLatencySamples() == 8;
                   },
                   test::yieldToWorker),
               "Preferred block-size change did not update latency"))
      return false;
    // Let the audio thread adopt the blockSize=16 engine before failing a reload.
    {
      const auto channels = std::max(pluginInputChannels, pluginOutputChannels);
      juce::AudioBuffer<float> adopt(channels, 16);
      adopt.clear();
      juce::MidiBuffer emptyMidi;
      if (!check(test::processRealtime(processor, adopt, emptyMidi),
                 "Engine adoption callback violated realtime audit"))
        return false;
    }
    const auto notificationsAtBlock16 = listener.notifications;

    // Failed reload retains the previous active engine and its latency.
    processor.loadFile(brokenSource, false);
    if (!check(test::waitUntil(
                   [&] {
                     test::service(processor);
                     return processor.workerStatus().hasError &&
                            !processor.workerStatus().compiling;
                   },
                   test::yieldToWorker),
               "Broken reload did not finish"))
      return false;
    if (!check(processor.workerStatus().active &&
                   processor.workerStatus().latencySamples == 8 &&
                   processor.getLatencySamples() == 8 &&
                   listener.notifications == notificationsAtBlock16,
               "Failed reload must retain previous engine latency"))
      return false;

    // Unloading resets latency back to zero and notifies the host.
    processor.unload();
    if (!check(test::waitUntil(
                   [&] {
                     test::service(processor);
                     return processor.getLatencySamples() == 0;
                   },
                   test::yieldToWorker),
               "Unload did not reset latency to zero"))
      return false;
    if (!check(listener.notifications == notificationsAtBlock16 + 1 &&
                   listener.observedLatency == 0 && listener.onMessageThread,
               "Unload did not notify latency reset on message thread"))
      return false;

    // Saved project image restores latency even after deleting the source file.
    const auto savedSource = root.getChildFile(
        product == Product::effect ? "saved-fx.onda" : "saved-synth.onda");
    if (!savedSource.replaceWithText(latencyProgram("latency 123")))
      return false;
    processor.loadFile(savedSource, false);
    processor.prepareToPlay(48'000.0, 64);
    if (!check(processor.getLatencySamples() == 123,
               "Saved fixture did not report 123-sample latency"))
      return false;
    juce::MemoryBlock savedState;
    processor.getStateInformation(savedState);
    if (!check(savedSource.deleteFile(), "Could not delete saved fixture"))
      return false;

    Processor restored(product);
    LatencyListener restoredListener(restored);
    restored.setStateInformation(savedState.getData(),
                                 static_cast<int>(savedState.getSize()));
    restored.prepareToPlay(48'000.0, 64);
    if (!check(restored.getLatencySamples() == 123 &&
                   restoredListener.notifications == 1 &&
                   restoredListener.onMessageThread,
               "Saved project image did not restore declared latency"))
      return false;

    // Restoring state on an already-active instance must not flicker latency
    // through zero while recompiling.
    const auto altSource = root.getChildFile(
        product == Product::effect ? "alt-fx.onda" : "alt-synth.onda");
    if (!altSource.replaceWithText(latencyProgram("latency 45")))
      return false;
    processor.loadFile(altSource, false);
    processor.prepareToPlay(48'000.0, 64);
    juce::MemoryBlock altState;
    processor.getStateInformation(altState);
    processor.unload(false);
    juce::MemoryBlock emptyState;
    processor.getStateInformation(emptyState);

    restoredListener.observedHistory.clear();
    const auto beforeSameRestore = restoredListener.notifications;
    restored.setStateInformation(savedState.getData(),
                                 static_cast<int>(savedState.getSize()));
    if (!check(test::waitUntil(
                   [&] {
                     test::service(restored);
                     return restored.workerStatus().active &&
                            !restored.workerStatus().compiling &&
                            restored.workerStatus().latencySamples == 123;
                   },
                   test::yieldToWorker),
               "Active same-latency state restore did not finish"))
      return false;
    test::service(restored);
    if (!check(restored.getLatencySamples() == 123 &&
                   restoredListener.notifications == beforeSameRestore &&
                   restoredListener.observedHistory.empty(),
               "Same-latency state restore emitted spurious latency flicker"))
      return false;

    restored.setStateInformation(altState.getData(),
                                 static_cast<int>(altState.getSize()));
    if (!check(test::waitUntil(
                   [&] {
                     test::service(restored);
                     return restored.workerStatus().active &&
                            !restored.workerStatus().compiling &&
                            restored.getLatencySamples() == 45;
                   },
                   test::yieldToWorker),
               "Active different-latency state restore did not update latency"))
      return false;
    if (!check(restoredListener.observedHistory == std::vector<int>{45},
               "Active different-latency state restore flickered through zero"))
      return false;

    restoredListener.observedHistory.clear();
    restored.setStateInformation(emptyState.getData(),
                                 static_cast<int>(emptyState.getSize()));
    if (!check(test::waitUntil(
                   [&] {
                     test::service(restored);
                     return restored.getLatencySamples() == 0;
                   },
                   test::yieldToWorker),
               "Empty state restore did not reset latency to zero"))
      return false;
    if (!check(restoredListener.observedHistory == std::vector<int>{0},
               "Empty state restore emitted unexpected latency history"))
      return false;

    // When both parameters and latency change asynchronously, both surfaces
    // must already be updated before either host listener callback runs.
    const auto paramLatencySource = root.getChildFile(
        product == Product::effect ? "param-latency-fx.onda"
                                   : "param-latency-synth.onda");
    if (!paramLatencySource.replaceWithText(
            "latency 77\n"
            "params { gain = 0.5 {0.0, 1.0} }\n"
            "outs { out1 }\n"
            "event note_on(id: i32, channel: i32, key: i32, velocity: f32) {}\n"
            "event note_off(id: i32, channel: i32, key: i32, velocity: f32) {}\n"
            "sample { out1 = gain }\n"))
      return false;
    const auto paramNotificationsBefore =
        restoredListener.parameterInfoNotifications;
    restored.loadFile(paramLatencySource, false);
    if (!check(test::waitUntil(
                   [&] {
                     test::service(restored);
                     return restored.getLatencySamples() == 77 &&
                            restoredListener.parameterInfoNotifications >
                                paramNotificationsBefore;
                   },
                   test::yieldToWorker),
               "Combined parameter and latency update did not arrive"))
      return false;
    if (!check(restoredListener.slot0NameAtLatency == "gain [Slot 1]" &&
                   restoredListener.latencyAtParamInfo == 77,
               "Host observed stale parameter or latency metadata during "
               "combined async update"))
      return false;

    // Off-message-thread preparation must defer listener notifications to the
    // message thread rather than calling listeners from a worker thread.
    Processor background(product);
    LatencyListener backgroundListener(background);
    background.setStateInformation(savedState.getData(),
                                   static_cast<int>(savedState.getSize()));
    std::thread prepareThread(
        [&] { background.prepareToPlay(48'000.0, 64); });
    prepareThread.join();
    if (!check(backgroundListener.notifications == 0 &&
                   backgroundListener.onMessageThread,
               "Background prepareToPlay notified latency off message thread"))
      return false;
    test::service(background);
    if (!check(background.getLatencySamples() == 123 &&
                   backgroundListener.notifications == 1 &&
                   backgroundListener.observedLatency == 123 &&
                   backgroundListener.onMessageThread,
               "Deferred latency update did not arrive on message thread"))
      return false;
  }

  return true;
}

bool exerciseLatencyCompensatedBypass() {
  const juce::File root{pathToJuce(testTemporaryRoot() / "latency-bypass")};
  if (!check(root.createDirectory().wasOk(),
             "Could not create latency-bypass test directory"))
    return false;

  constexpr int latency = 7;
  // Wet signal is a constant +2.0 on ch0 (and -2.0 on ch1) so it is clearly
  // distinguishable from the delayed dry ramp while testing both settled
  // bypass and the 5 ms crossfade.
  juce::String sourceText = "latency 7\n";
  if constexpr (pluginInputChannels > 0) {
    sourceText += "ins { in1";
    if constexpr (pluginInputChannels > 1)
      sourceText += ", in2";
    sourceText += " }\n";
  }
  sourceText += "outs { out1";
  if constexpr (pluginOutputChannels > 1)
    sourceText += ", out2";
  sourceText += " }\n"
                "event note_on(id: i32, channel: i32, key: i32, velocity: f32) {}\n"
                "event note_off(id: i32, channel: i32, key: i32, velocity: f32) {}\n"
                "sample { out1 = 2.0";
  if constexpr (pluginOutputChannels > 1)
    sourceText += "; out2 = -2.0";
  sourceText += " }\n";

  const auto source = root.getChildFile("delayed.onda");
  if (!source.replaceWithText(sourceText))
    return false;

  const auto channels = std::max(pluginInputChannels, pluginOutputChannels);
  const auto inputSample = [](const int channel, const int index) noexcept {
    return static_cast<float>((channel + 1) * 1000 + index + 1) * 0.001F;
  };

  for (const auto product : {Product::effect, Product::instrument}) {
    Processor processor(product);
    processor.loadFile(source, false);
    processor.prepareToPlay(1000.0, 32);
    if (!check(processor.getLatencySamples() == latency,
               "Latency-bypass test program did not report expected latency"))
      return false;

    // 1000 Hz => 5 ms bypass fade is 5 samples.
    test::BypassReference reference(1000.0);
    struct Step {
      bool bypassed;
      int frames;
    };
    // Exercise 0, < L, == L, > L, wraparound, reversals, and settled bypass.
    constexpr std::array steps{
        Step{false, 0},  Step{false, 3}, Step{false, 7}, Step{true, 2},
        Step{true, 5},   Step{true, 11}, Step{false, 3}, Step{true, 0},
        Step{true, 9},   Step{true, 19},
    };
    int totalFrames = 0;
    for (const auto step : steps) {
      juce::AudioBuffer<float> audio(channels, step.frames);
      for (int ch = 0; ch < channels; ++ch) {
        auto *samples = audio.getWritePointer(ch);
        for (int frame = 0; frame < step.frames; ++frame)
          samples[frame] = inputSample(ch, totalFrames + frame);
      }
      juce::MidiBuffer midi;
      reference.begin(step.bypassed, step.frames);
      if (!check(test::processRealtime(processor, audio, midi, step.bypassed),
                 "Latency-compensated bypass violated realtime audit"))
        return false;
      for (int ch = 0; ch < pluginOutputChannels; ++ch) {
        const auto wet = ch == 0 ? 2.0F : (ch == 1 ? -2.0F : 0.0F);
        for (int frame = 0; frame < step.frames; ++frame) {
          const auto sampleIndex = totalFrames + frame;
          const auto dry =
              product == Product::effect && ch < pluginPassthroughChannels &&
                      sampleIndex >= latency
                  ? inputSample(ch, sampleIndex - latency)
                  : 0.0F;
          const auto expected = reference.mix(wet, dry, frame);
          if (!test::withinTolerance(audio.getSample(ch, frame) - expected,
                                     1.0e-5F)) {
            std::cerr << processor.getName() << " latency-bypass mismatch at "
                      << "ch " << ch << " sample " << sampleIndex << ": actual "
                      << audio.getSample(ch, frame) << ", expected " << expected
                      << '\n';
            return false;
          }
        }
      }
      reference.end(step.frames);
      totalFrames += step.frames;
    }

    // Reset must clear the dry bypass delay buffer back to silence.
    processor.reset();
    juce::AudioBuffer<float> afterReset(channels, 12);
    for (int ch = 0; ch < channels; ++ch) {
      auto *samples = afterReset.getWritePointer(ch);
      for (int frame = 0; frame < 12; ++frame)
        samples[frame] = inputSample(ch, 500 + frame);
    }
    juce::MidiBuffer midi;
    if (!check(test::processRealtime(processor, afterReset, midi, true),
               "Post-reset bypassed callback violated realtime audit"))
      return false;
    for (int ch = 0; ch < pluginOutputChannels; ++ch) {
      for (int frame = 0; frame < 12; ++frame) {
        const auto expected =
            product == Product::effect && ch < pluginPassthroughChannels &&
                    frame >= latency
                ? inputSample(ch, 500 + frame - latency)
                : 0.0F;
        if (!test::withinTolerance(afterReset.getSample(ch, frame) - expected,
                                   1.0e-5F)) {
          std::cerr << processor.getName()
                    << " post-reset bypass delay mismatch at ch " << ch
                    << " frame " << frame << ": actual "
                    << afterReset.getSample(ch, frame) << ", expected "
                    << expected << '\n';
          return false;
        }
      }
    }
  }

  return true;
}
