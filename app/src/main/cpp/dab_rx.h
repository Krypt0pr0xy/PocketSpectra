// SPDX-License-Identifier: GPL-2.0-or-later
// DAB+ receiver built on the welle.io backend (third_party/welle.io). The engine feeds raw
// samples into DabInput; welle.io calls back with ensemble, service, audio, text and slide data.
#pragma once
#include "audio_out.h"
#include "radio-receiver.h"
#include <functional>
#include <memory>
#include <mutex>
#include <string>

// Feeds samples from the stick into the welle.io backend.
// Implements welle.io's input device: samples come from the stick via a ring buffer,
// retuning is forwarded to the engine through onTune.
class DabInput : public InputInterface {
public:
    SpscRing<cf> ring{1 << 21};
    std::function<void(int)> onTune;
    std::vector<cf> tmp;

    void push(const uint8_t* cu8, size_t nBytes) {
        size_t n = nBytes / 2;
        if (tmp.size() < n) tmp.resize(n);
        cu8ToComplex(cu8, tmp.data(), n);
        ring.write(tmp.data(), n);
    }
    void setFrequency(int f) override { freq_ = f; if (onTune) onTune(f); }
    int getFrequency() const override { return freq_; }
    bool is_ok() override { return true; }
    bool restart() override { return true; }
    void stop() override {}
    void reset() override { ring.clear(); }
    int32_t getSamples(DSPCOMPLEX* buffer, int32_t size) override { return (int32_t)ring.read(buffer, size); }
    std::vector<DSPCOMPLEX> getSpectrumSamples(int) override { return {}; }
    int32_t getSamplesToRead() override { return (int32_t)ring.available(); }
    float setGain(int) override { return 0; }
    float getGain() const override { return 0; }
    int getGainCount() override { return 0; }
    void setAgc(bool) override {}
    std::string getDescription() override { return "RTL-SDR (Android)"; }
private:
    int freq_ = 0;
};

// Glue between welle.io and the app: collects the state the UI polls (stateJson(), slide())
// and sends decoded audio (PCM from the AAC decoder) to AudioOut.
class DabRx : public SampleSink, public RadioControllerInterface, public ProgrammeHandlerInterface {
public:
    static constexpr int kInputRate = 2048000;
    explicit DabRx(AudioOut& audio);
    ~DabRx() override;

    void onSamples(const uint8_t* cu8, size_t nBytes) override { input_.push(cu8, nBytes); }

    // (re)starts the decoder for a new channel; the caller tunes the stick
    void restart(bool scan);
    void shutdown();
    bool play(uint32_t sid);
    void stopAudio();
    // Ensemble name, services, signal, SNR, error counters and radio text as JSON for Kotlin.
    std::string stateJson();
    // Latest slideshow image (JPEG/PNG bytes); id changes whenever a new picture arrived.
    std::vector<uint8_t> slide(int* id);

    // RadioControllerInterface
    void onSNR(float snr) override;
    // welle.io's frequency correction (coarse + fine, Hz): how far the ensemble lies above the
    // tuned channel frequency. Used for the automatic stick calibration.
    void onFrequencyCorrectorChange(int fine, int coarse) override { corrHz_.store(fine + coarse); }
    void onSyncChange(char isSync) override;
    void onSignalPresence(bool isSignal) override;
    void onServiceDetected(uint32_t) override {}
    void onNewEnsemble(uint16_t eId) override;
    void onSetEnsembleLabel(DabLabel& label) override;
    void onDateTimeUpdate(const dab_date_time_t&) override {}
    void onFIBDecodeSuccess(bool, const uint8_t*) override {}
    void onNewImpulseResponse(std::vector<float>&&) override {}
    void onConstellationPoints(std::vector<DSPCOMPLEX>&&) override {}
    void onNewNullSymbol(std::vector<DSPCOMPLEX>&&) override {}
    void onTIIMeasurement(tii_measurement_t&&) override {}
    void onMessage(message_level_t level, const std::string& text, const std::string& text2) override;
    void onRestartService() override { restartPending_.store(true); }

    // ProgrammeHandlerInterface
    void onFrameErrors(int e) override { frameErrors_.store(e); }
    void onNewAudio(std::vector<int16_t>&& audioData, int sampleRate, const std::string& mode) override;
    void onRsErrors(bool, int) override {}
    void onAacErrors(int e) override { aacErrors_.store(e); }
    void onNewDynamicLabel(const std::string& label) override;
    void onMOT(const mot_file_t& mot_file) override;
    void onPADLengthError(size_t, size_t) override {}

private:
    void resetState();
    AudioOut& audio_;
    DabInput input_;
    std::mutex rxMtx_;     // guards rx_
    std::unique_ptr<RadioReceiver> rx_;
    std::mutex stateMtx_;  // guards state below, written by backend threads
    std::string ensembleLabel_, dls_, audioMode_;
    uint16_t ensembleId_ = 0;
    int signal_ = -1, sync_ = 0;
    float snr_ = 0;
    std::atomic<int> corrHz_{0};
    std::vector<uint8_t> slide_;
    int slideId_ = 0;
    uint32_t playingSid_ = 0;
    std::atomic<int> frameErrors_{0}, aacErrors_{0};
    std::atomic<bool> restartPending_{false}, audioActive_{false};
};
