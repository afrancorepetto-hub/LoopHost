#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;
struct TestGain : AudioProcessor {
  TestGain() : AudioProcessor (BusesProperties().withInput ("In", AudioChannelSet::stereo(), true).withOutput ("Out", AudioChannelSet::stereo(), true)) {
    addParameter (gain = new AudioParameterFloat (ParameterID { "gain", 1 }, "Gain", 0.0f, 1.0f, 0.5f)); }
  AudioParameterFloat* gain;
  void prepareToPlay (double, int) override {} void releaseResources() override {}
  void processBlock (AudioBuffer<float>& b, MidiBuffer& m) override { for (auto meta : m) { auto x = meta.getMessage(); if (x.isController() && x.getControllerNumber() == 7) *gain = x.getControllerValue() / 127.0f; } b.applyGain (gain->get()); }
  const String getName() const override { return "TestGain"; }
  bool acceptsMidi() const override { return true; } bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 0; }
  AudioProcessorEditor* createEditor() override { return new GenericAudioProcessorEditor (*this); } bool hasEditor() const override { return true; }
  int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; } void setCurrentProgram (int) override {}
  const String getProgramName (int) override { return {}; } void changeProgramName (int, const String&) override {}
  void getStateInformation (MemoryBlock& d) override { MemoryOutputStream (d, true).writeFloat (gain->get()); }
  void setStateInformation (const void* d, int n) override { if (n >= 4) *gain = MemoryInputStream (d, (size_t) n, false).readFloat(); }
};
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TestGain(); }
