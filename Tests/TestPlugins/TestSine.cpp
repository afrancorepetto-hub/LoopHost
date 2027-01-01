#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;
struct TestSine : AudioProcessor {
  TestSine() : AudioProcessor (BusesProperties().withOutput ("Out", AudioChannelSet::stereo(), true)) {}
  double sr = 48000, phase = 0, freq = 0; int note = -1;
  void prepareToPlay (double s, int) override { sr = s; }
  void releaseResources() override {}
  void processBlock (AudioBuffer<float>& b, MidiBuffer& m) override {
    b.clear(); int pos = 0;
    auto render = [&](int to){ for (int i = pos; i < to; ++i) { float v = note >= 0 ? 0.25f * (float) std::sin (phase) : 0.0f; phase += 2*MathConstants<double>::pi*freq/sr; for (int c=0;c<b.getNumChannels();++c) b.setSample(c,i,v);} pos = to; };
    for (auto meta : m) { render (meta.samplePosition); auto msg = meta.getMessage();
      if (msg.isNoteOn()) { note = msg.getNoteNumber(); freq = MidiMessage::getMidiNoteInHertz (note); }
      else if ((msg.isNoteOff() && msg.getNoteNumber()==note) || msg.isAllNotesOff()) note = -1; }
    render (b.getNumSamples());
  }
  const String getName() const override { return "TestSine"; }
  bool acceptsMidi() const override { return true; } bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 0; }
  AudioProcessorEditor* createEditor() override { return new GenericAudioProcessorEditor (*this); } bool hasEditor() const override { return true; }
  int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; } void setCurrentProgram (int) override {}
  const String getProgramName (int) override { return {}; } void changeProgramName (int, const String&) override {}
  void getStateInformation (MemoryBlock& d) override { d.append ("sine", 4); } void setStateInformation (const void*, int) override {}
};
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TestSine(); }
