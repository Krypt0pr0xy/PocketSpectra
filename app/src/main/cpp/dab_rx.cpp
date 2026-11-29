// SPDX-License-Identifier: GPL-2.0-or-later
// DAB+ glue to welle.io, see dab_rx.h. welle.io calls the on...() methods from its own threads;
// everything they write is guarded by stateMtx_ and read by stateJson() for the UI.
#include "dab_rx.h"
#include <sstream>

static std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': break;
            case '\t': o += ' '; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += (char)c;
                }
        }
    }
    return o;
}

static std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') i++;
    return s.substr(i);
}

DabRx::DabRx(AudioOut& audio) : audio_(audio) {}

DabRx::~DabRx() { shutdown(); }

void DabRx::resetState() {
    std::lock_guard<std::mutex> l(stateMtx_);
    ensembleLabel_.clear();
    dls_.clear();
    audioMode_.clear();
    ensembleId_ = 0;
    signal_ = -1;
    sync_ = 0;
    snr_ = 0;
    corrHz_.store(0);
    slide_.clear();
    slideId_ = 0;
    playingSid_ = 0;
}

// Creates a fresh welle.io receiver for the current channel. With scan = true it only looks
// for an ensemble (used by the channel scan), otherwise it decodes as usual.
void DabRx::restart(bool scan) {
    std::lock_guard<std::mutex> l(rxMtx_);
    audioActive_.store(false);
    rx_.reset();
    resetState();
    input_.ring.clear();
    audio_.flush();
    RadioReceiverOptions opts;
    rx_ = std::make_unique<RadioReceiver>(*this, input_, opts, 1);
    rx_->restart(scan);
}

void DabRx::shutdown() {
    std::lock_guard<std::mutex> l(rxMtx_);
    audioActive_.store(false);
    rx_.reset();
    resetState();
}

// Starts audio of one service of the ensemble (by service ID).
bool DabRx::play(uint32_t sid) {
    std::lock_guard<std::mutex> l(rxMtx_);
    if (!rx_) return false;
    for (auto& s : rx_->getServiceList()) {
        if (s.serviceId == sid && rx_->serviceHasAudioComponent(s)) {
            {
                std::lock_guard<std::mutex> sl(stateMtx_);
                dls_.clear();
                slide_.clear();
                audioMode_.clear();
                playingSid_ = sid;
            }
            audio_.flush();
            audioActive_.store(true);
            return rx_->playSingleProgramme(*this, "", s);
        }
    }
    return false;
}

void DabRx::stopAudio() {
    std::lock_guard<std::mutex> l(rxMtx_);
    audioActive_.store(false);
    if (rx_) {
        uint32_t sid;
        {
            std::lock_guard<std::mutex> sl(stateMtx_);
            sid = playingSid_;
            playingSid_ = 0;
        }
        if (sid) rx_->removeServiceToDecode(rx_->getService(sid));
    }
}

// Hand-written JSON (no library needed); also replays the service if welle.io asked for a restart.
std::string DabRx::stateJson() {
    if (restartPending_.exchange(false)) {
        uint32_t sid;
        {
            std::lock_guard<std::mutex> sl(stateMtx_);
            sid = playingSid_;
        }
        if (sid) play(sid);
    }
    std::ostringstream o;
    std::lock_guard<std::mutex> l(rxMtx_);
    o << "{\"services\":[";
    if (rx_) {
        bool first = true;
        for (auto& s : rx_->getServiceList()) {
            std::string label = trim(s.serviceLabel.utf8_label());
            if (label.empty() || !rx_->serviceHasAudioComponent(s)) continue;
            int bitrate = 0;
            bool plus = false;
            for (auto& sc : rx_->getComponents(s)) {
                if (sc.transportMode() != TransportMode::Audio) continue;
                plus = sc.audioType() == AudioServiceComponentType::DABPlus;
                auto sub = rx_->getSubchannel(sc);
                if (sub.subChId >= 0) bitrate = sub.bitrate();
                break;
            }
            if (!first) o << ',';
            first = false;
            o << "{\"sid\":" << s.serviceId << ",\"label\":\"" << jsonEscape(label) << "\",\"pty\":" << s.programType
              << ",\"bitrate\":" << bitrate << ",\"plus\":" << (plus ? "true" : "false") << '}';
        }
    }
    std::lock_guard<std::mutex> sl(stateMtx_);
    o << "],\"ensemble\":\"" << jsonEscape(trim(ensembleLabel_)) << "\",\"eid\":" << ensembleId_
      << ",\"signal\":" << signal_ << ",\"sync\":" << sync_ << ",\"snr\":" << (std::isfinite(snr_) ? snr_ : 0.f) << ",\"corr\":" << corrHz_.load()
      << ",\"dls\":\"" << jsonEscape(dls_) << "\",\"mode\":\"" << jsonEscape(audioMode_)
      << "\",\"playing\":" << playingSid_ << ",\"slideId\":" << slideId_
      << ",\"frameErrors\":" << frameErrors_.load() << ",\"aacErrors\":" << aacErrors_.load() << '}';
    return o.str();
}

std::vector<uint8_t> DabRx::slide(int* id) {
    std::lock_guard<std::mutex> l(stateMtx_);
    *id = slideId_;
    return slide_;
}

void DabRx::onSNR(float snr) {
    std::lock_guard<std::mutex> l(stateMtx_);
    snr_ = snr;
}

void DabRx::onSyncChange(char isSync) {
    std::lock_guard<std::mutex> l(stateMtx_);
    sync_ = isSync ? 1 : 0;
    if (isSync) signal_ = 1;
}

void DabRx::onSignalPresence(bool isSignal) {
    std::lock_guard<std::mutex> l(stateMtx_);
    signal_ = isSignal ? 1 : 0;
}

void DabRx::onNewEnsemble(uint16_t eId) {
    std::lock_guard<std::mutex> l(stateMtx_);
    ensembleId_ = eId;
}

void DabRx::onSetEnsembleLabel(DabLabel& label) {
    std::lock_guard<std::mutex> l(stateMtx_);
    ensembleLabel_ = label.utf8_label();
}

void DabRx::onMessage(message_level_t level, const std::string& text, const std::string& text2) {
    if (level == message_level_t::Error)
        LOGW("DAB: %s %s", text.c_str(), text2.c_str());
    else
        LOGI("DAB: %s %s", text.c_str(), text2.c_str());
}

// Decoded PCM from welle.io (AAC for DAB+, MP2 for DAB); the output follows its sample rate.
void DabRx::onNewAudio(std::vector<int16_t>&& audioData, int sampleRate, const std::string& mode) {
    if (!audioActive_.load()) return;
    {
        std::lock_guard<std::mutex> l(stateMtx_);
        audioMode_ = mode;
    }
    if (audio_.sampleRate() != sampleRate) audio_.start(sampleRate);
    audio_.writeS16(audioData.data(), audioData.size() / 2);
}

void DabRx::onNewDynamicLabel(const std::string& label) {
    std::lock_guard<std::mutex> l(stateMtx_);
    dls_ = label;
}

// MOT slideshow: picture sent alongside the programme (cover, station logo, news).
void DabRx::onMOT(const mot_file_t& mot) {
    std::lock_guard<std::mutex> l(stateMtx_);
    slide_ = mot.data;
    slideId_++;
}
