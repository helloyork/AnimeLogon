#include "animelogon/scenepreview.h"
#include <d3d10.h>
#include <mfapi.h>
#include <algorithm>
#include <cmath>
#include "animelogon/bitmap.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "player.h"
#include "layout.h"
#include "readback.h"
#include "preview_video_vs.h"
#include "preview_video_ps.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
struct Preview::State {
    Host host;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IMFDXGIDeviceManager> manager;
    VideoPlayer player;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    // The video is handed over whole: the renderer fits it into its node's box.
    Scaling fit = Scaling::Stretch;
    skin::Values values;
    scenegraph::Document document;
    LONG requested = 0;
    bool mf = false, hasVideo = false, videoReady = false;
    bool author = false;
    double videoTime = -1;
    std::wstring videoPath;
    bool sent = false;
    bool sentRunning = false;
    double sentTime = -1;
    Inputs sentInputs;
    std::vector<uint8_t> still;
    // Newest's: the frame given last, the one being read back, and one the host holds meanwhile, each
    // with the sequence it was drawn from; and the first sequence to show the newest values, moment
    // and video frame. What else moves by itself, as the time of day does, makes no frame stale.
    std::shared_ptr<plugin::Layers> last = std::make_shared<plugin::Layers>();
    bool any = false, waiting = false;
    Readback readback;
    LONG reading = 0, held = 0, wanted = 0, reached = 0;
    ULONGLONG asked = 0;  // when Newest was first asked, once the renderer ran
    bool arriving = false;     // the renderer's process is being made aside, and has not run yet
    std::wstring startFailed;  // why that process could not be made
    // Whether the process made aside is there yet; once it is, it runs.
    void Arrive() {
        if (!arriving) return;
        std::wstring why;
        const Host::Arrival arrival = host.Arrive(&why);
        if (arrival == Host::Arrival::Waiting) return;
        arriving = false;
        if (arrival == Host::Arrival::Failed) startFailed = why.empty() ? L"renderer could not start" : why;
    }
    void Take() {
        if (host.Poll()) { waiting = true; held = host.FrameSequence(); }
        if (waiting && host.Ready() && !readback.Pending() && readback.Begin(device.Get(), context.Get(), host)) {
            waiting = false; reading = held;
        }
    }
    bool Rewind(double time, std::wstring *why) {
        if (!hasVideo || time >= sentTime) return true;
        sent=false; videoReady=false; videoTime=-1;
        if (!player.Open(videoPath,device.Get(),manager.Get())) { if (why) *why=L"video preview could not rewind"; return false; }
        return true;
    }
    // Hands the renderer the video's frame at `time`; whether it was a new one.
    bool FeedVideo(double time) {
        if (!hasVideo) return false;
        VideoPlayer::Frame frame; bool changed=false;
        if (!player.FrameAt(time,&frame,&changed) || (!changed && videoReady)) return false;
        const bool updated=videoReady=host.UpdateVideo([&](ID3D11Texture2D *t) { Video(t,frame); });
        if (updated) videoTime=frame.time;
        return updated;
    }
    // Asks for a frame when anything it shows is another than last time.
    void Request(const Inputs &input, bool running, bool videoUpdated) {
        const auto &d=input.data, &was=sentInputs.data;
        const bool marks = !sent || d.time != sentTime || videoUpdated || running != sentRunning || input.framing != sentInputs.framing || input.pieces != sentInputs.pieces;
        const bool request = marks || d.day != was.day ||
            d.battery != was.battery || d.progress != was.progress || d.mediaState != was.mediaState || d.wake != was.wake ||
            d.audio != was.audio || d.audioSmoothed != was.audioSmoothed || d.batteryState != was.batteryState || d.powerSource != was.powerSource || d.month != was.month;
        if (!request) return;
        Inputs in=input; in.values=values; requested=host.SetRunning(running,in,60,true);
        if (marks) wanted=requested;
        sent=true; sentRunning=running; sentTime=d.time; sentInputs=input;
    }
    ~State() { player.Close(); host.Stop(); if (mf) MFShutdown(); }
    struct Params {
        float scale[2]{}, offset[2]{}, uvMax[2]{};
        float dim = 0, source = 1, mix = 0, padding[3]{}, liveScale[2]{}, liveOffset[2]{};
        float hdr = 0, sourcePeak = 0, white = 0, peak = 0;  // an HDR video frame: never here (scene videos are SDR)
        float stillMix = 0, unused[3]{};                     // a still over the frame: never here either
    };
    void Video(ID3D11Texture2D *texture, const VideoPlayer::Frame &frame) {
        D3D11_TEXTURE2D_DESC d{}; texture->GetDesc(&d);
        ComPtr<ID3D11RenderTargetView> view;
        if (FAILED(device->CreateRenderTargetView(texture,nullptr,&view))) return;
        const RECT canvas{0,0,(LONG)d.Width,(LONG)d.Height};
        const auto m = layout::Map(player.width(),player.height(),canvas,canvas,fit);
        Params p; p.scale[0]=m.scaleX; p.scale[1]=m.scaleY; p.offset[0]=m.offsetX; p.offset[1]=m.offsetY;
        p.uvMax[0]=frame.uMax; p.uvMax[1]=frame.vMax;
        context->UpdateSubresource(constants.Get(),0,nullptr,&p,0,0);
        D3D11_VIEWPORT vp{0,0,(float)d.Width,(float)d.Height,0,1}; context->RSSetViewports(1,&vp);
        auto *rtv=view.Get(); context->OMSetRenderTargets(1,&rtv,nullptr);
        context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0); context->PSSetShader(ps.Get(),nullptr,0);
        auto *cb=constants.Get(); context->PSSetConstantBuffers(0,1,&cb);
        auto *ss=sampler.Get(); context->PSSetSamplers(0,1,&ss);
        ID3D11ShaderResourceView *views[]{frame.luma,frame.chroma}; context->PSSetShaderResources(0,2,views);
        context->Draw(3,0); ID3D11ShaderResourceView *none[2]{};
        context->PSSetShaderResources(0,2,none); context->OMSetRenderTargets(0,nullptr,nullptr);
    }
};
Preview::Preview() = default;
Preview::~Preview() = default;
bool Preview::Open(const WallpaperInfo &w, int width, int height, const skin::Values &values, std::wstring *why, bool author,
                   RenderQuality quality, size_t room, bool aside) {
    s_.reset(); auto s = std::make_unique<State>(); Files files; scenegraph::Document doc;
    const auto dir=w.scenePath.substr(0,w.scenePath.find_last_of(L'\\'));
    // A scene the PC is too slow for, or one in the first scene format, shows its still picture.
    if ((!author && w.sceneFps == 0 && quality == RenderQuality::Auto) || w.sceneLegacy) {
        if (!secure::ReadFileBytes(dir+L"\\still.bmp",&s->still,(size_t)bitmap::kHeaderBytes+64ull*1024*1024) || s->still.empty()) {
            if (why) *why=L"scene still is unavailable"; return false;
        }
        s_=std::move(s); return true;
    }
    if (!LoadFiles(dir,false,&files,&doc,why)) return false;
    if (!Device(&s->device,why)) return false;
    s->document=doc;
    s->author=author;
    for (const auto &[key,value] : values) if (scenegraph::Accepts(doc,key,value)) s->values[key]=value;
    AddChosenPictures(doc,s->values,&files);
    s->device->GetImmediateContext(&s->context);
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(s->device.As(&multithread))) multithread->SetMultithreadProtected(TRUE);
    const double ratio = w.sceneTrialWidth > 0 ? std::sqrt((double)w.sceneTrialWidth*w.sceneTrialHeight/((double)width*height)) : 1;
    Options options;
    options.tier=author ? Tier{true,0,1} : Tier{w.sceneTrialWidth > 0,w.sceneFps,std::clamp((float)(w.sceneScale/100.0*ratio),.5f,1.f)};
    // The author's tool always shows the scene as it is, at full resolution.
    options.quality=author ? RenderQuality::Highest : quality;
    options.initial.values=s->values;
    options.room=room;
    options.aside=aside;
    if (!s->host.Start(s->device.Get(),files,width,height,options,why)) return false;
    s->arriving=aside;
    if (!w.videoPath.empty()) {
        s->videoPath=w.videoPath;
        s->mf = SUCCEEDED(MFStartup(MF_VERSION)); UINT token=0;
        if (!s->mf || FAILED(MFCreateDXGIDeviceManager(&token,&s->manager)) || FAILED(s->manager->ResetDevice(s->device.Get(),token)) ||
            !s->player.Open(w.videoPath,s->device.Get(),s->manager.Get())) return false;
        if (FAILED(s->device->CreateVertexShader(g_preview_vs,sizeof(g_preview_vs),nullptr,&s->vs)) ||
            FAILED(s->device->CreatePixelShader(g_preview_ps,sizeof(g_preview_ps),nullptr,&s->ps))) return false;
        D3D11_BUFFER_DESC cb{}; cb.ByteWidth=sizeof(State::Params); cb.Usage=D3D11_USAGE_DEFAULT; cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC sampler{}; sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP; sampler.MaxLOD=D3D11_FLOAT32_MAX;
        if (FAILED(s->device->CreateBuffer(&cb,nullptr,&s->constants)) || FAILED(s->device->CreateSamplerState(&sampler,&s->sampler))) return false;
        s->hasVideo=true;
    }
    s_=std::move(s); return true;
}
void Preview::SetValues(const skin::Values &values) {
    if (!s_) return;
    skin::Values accepted;
    for (const auto &[key,value] : values) if (scenegraph::Accepts(s_->document,key,value)) accepted[key]=value;
    if (s_->values != accepted) { s_->values=std::move(accepted); s_->sent=false; }
}
bool Preview::Failed(std::wstring *why) const {
    if (!s_) { if (why) *why=L"scene preview is unavailable"; return true; }
    if (!s_->still.empty()) return false;
    if (s_->player.failed()) { if (why) *why=s_->player.failure(); return true; }
    if (!s_->startFailed.empty()) { if (why) *why=s_->startFailed; return true; }
    if (s_->host.Failed(why)) return true;
    if (s_->any || !s_->asked || GetTickCount64()-s_->asked <= kFirstFrameMs) return false;
    if (why) *why=Format(L"it drew nothing in %llu s",kFirstFrameMs/1000);
    return true;
}
bool Preview::Frame(const Inputs &input, bool running, std::vector<uint8_t> *bitmap, std::wstring *why) {
    if (s_) s_->Arrive();
    if (!s_ || Failed(why)) return false;
    if (!s_->still.empty()) { *bitmap=s_->still; return true; }
    auto &s=*s_; s.host.Poll();
    if (!s.Rewind(input.data.time,why)) return false;
    const bool received=s.sent && s.host.Ready() && s.host.FrameSequence() >= s.requested;
    std::vector<uint8_t> completed;
    if (received) completed=s.host.Bitmap(why);
    s.Request(input,running,s.FeedVideo(input.data.time));
    if ((s.hasVideo && !s.videoReady) || (!running && s.host.FrameSequence() < s.requested)) return false;
    if (s.author && s.hasVideo && input.data.time-s.videoTime > s.player.frameSeconds()*1.25) return false;
    *bitmap=std::move(completed); return !bitmap->empty();
}
bool Preview::Still() const { return s_ && !s_->still.empty(); }
bool Preview::Arriving() const { return s_ && s_->arriving; }
std::shared_ptr<const plugin::Layers> Preview::Newest(const Inputs &input, bool running, bool *fresh, std::wstring *why) {
    *fresh=false;
    if (Still()) return nullptr;
    if (s_) s_->Arrive();
    if (Failed(why)) return nullptr;
    auto &s=*s_;
    if (!s.asked && !s.arriving) s.asked=GetTickCount64();
    if (!s.Rewind(input.data.time,why)) return nullptr;
    s.Request(input,running,s.FeedVideo(input.data.time));
    LONG drawn=0;
    // The one asked for before, and the next if the card has it already.
    for (int i=0;i<2;++i) {
        const LONG of=s.reading;
        // Into the last one's memory, unless somebody still holds that one.
        const auto into = s.last.use_count() == 1 ? s.last : std::make_shared<plugin::Layers>();
        if (s.readback.Finish(s.context.Get(),&into->width,&into->height,&into->back,&into->pieces)) {
            s.last=into;
            // Until the video's first frame has come, the still under the preview is better than the poster.
            if (!s.hasVideo || s.videoReady || s.any) { *fresh=s.any=true; drawn=of; }
        }
        s.Take();
    }
    if (*fresh) s.reached=drawn;
    s.last->current=s.sent && s.reached >= s.wanted;
    return s.any ? s.last : nullptr;
}
}
