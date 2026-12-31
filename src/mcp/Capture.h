#pragma once
#include "GeraNESApp/AudioOutputBase.h"
#include <deque>
#include <cmath>
#include <fstream>

namespace GeraNES {

// A device-free sink. Only render samples when a client requests capture.
class McpAudio final : public AudioOutputBase {
    unsigned fraction = 0;
public:
    bool enabled = false;
    std::deque<int16_t> pcm;
    uint64_t sampleCount=0, generation=0;

    McpAudio() { initChannels(44100); }

    void clearAudioBuffers() override {
        AudioOutputBase::clearAudioBuffers();
        pcm.clear();
        ++generation;
        fraction = 0;
    }

    // The mixer queues DMC and expansion samples until render consumes them.
    // Do not grow those queues during long runs with capture disabled.
    void addSample(float v) override {
        if(enabled) AudioOutputBase::addSample(v);
    }
    void addSampleDirect(float period,float v) override {
        if(enabled) AudioOutputBase::addSampleDirect(period,v);
    }
    void processExpansionAudioSample(float v,float weight) override {
        if(enabled) AudioOutputBase::processExpansionAudioSample(v,weight);
    }

    void render(uint32_t ms) override {
        if(!enabled) return;
        fraction += ms * outputSampleRate();
        while(fraction >= 1000) {
            pcm.push_back(static_cast<int16_t>(mixMono()*32767));
            ++sampleCount;
            if(pcm.size() > 88200) pcm.pop_front();
            fraction -= 1000;
        }
    }

    std::vector<uint8_t> wav(int ms) const {
        if(pcm.empty()) throw std::runtime_error("Enable audio capture and advance first");
        size_t count = std::min<size_t>(pcm.size(),ms*44100/1000);
        std::vector<uint8_t> data;
        auto tag = [&](std::string_view s){ data.insert(data.end(),s.begin(),s.end()); };
        auto number = [&](unsigned n,int bytes=4){
            for(int i=0;i<bytes;++i) data.push_back(n>>(8*i));
        };
        tag("RIFF"); number(36+count*2); tag("WAVEfmt "); number(16);
        number(1,2); number(1,2); number(44100); number(88200); number(2,2); number(16,2);
        tag("data"); number(count*2);
        for(auto it=pcm.end()-count;it!=pcm.end();++it) number(uint16_t(*it),2);
        return data;
    }
};

class McpVideo {
    std::ofstream stream;
public:
    int frames = 0;
    bool active() const { return stream.is_open(); }
    void start(const std::filesystem::path& path,int fps) {
        if(active()) throw std::runtime_error("Already recording");
        stream.open(path,std::ios::binary);
        if(!stream) throw std::runtime_error("Cannot create video");
        frames = 0;
        stream << "YUV4MPEG2 W256 H240 F" << fps << ":1 Ip A1:1 C444\n";
    }
    void append(const uint32_t* pixels) {
        constexpr int size = 256*240;
        std::vector<uint8_t> planes(3*size);
        for(int i=0;i<size;++i) {
            int r=pixels[i]&255, g=(pixels[i]>>8)&255, b=(pixels[i]>>16)&255;
            planes[i] = 16+((66*r+129*g+25*b+128)>>8);
            planes[size+i] = 128+((-38*r-74*g+112*b+128)>>8);
            planes[2*size+i] = 128+((112*r-94*g-18*b+128)>>8);
        }
        stream << "FRAME\n";
        stream.write(reinterpret_cast<const char*>(planes.data()),planes.size());
        if(!stream) { stream.close(); throw std::runtime_error("Video write failed"); }
        if(++frames == 1800) stop();
    }
    void stop() {
        if(active()) stream.close();
        if(stream.fail()) throw std::runtime_error("Video flush failed");
    }
};
}
