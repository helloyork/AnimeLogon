// The body of an answer to one of the page's requests, as the stream WebView2 reads it from.
//
// WebView2 reads a response's stream on the window's thread unless the stream is agile, and an answer of
// several megabytes is read piece by piece. This one is agile (IAgileObject, and it marshals free-threaded),
// so WebView2 reads it on a thread of its own; and it holds the bytes it is given without copying them, so
// that an answer made on another thread (answering.h) is handed over as it is.
#pragma once

#include <windows.h>
#include <objidl.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace app {

class BodyStream final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          Microsoft::WRL::ChainInterfaces<IStream, ISequentialStream>, IAgileObject,
                                          Microsoft::WRL::FtmBase> {
public:
    explicit BodyStream(std::shared_ptr<const std::vector<uint8_t>> bytes) : bytes_(std::move(bytes)) {}

    // ISequentialStream
    STDMETHODIMP Read(void *to, ULONG wanted, ULONG *read) override {
        if (!to) return STG_E_INVALIDPOINTER;
        std::lock_guard<std::mutex> hold(mutex_);
        const size_t left = at_ < bytes_->size() ? bytes_->size() - (size_t)at_ : 0;
        const ULONG n = (ULONG)std::min<size_t>(left, wanted);
        if (n) std::memcpy(to, bytes_->data() + at_, n);
        at_ += n;
        if (read) *read = n;
        return n < wanted ? S_FALSE : S_OK;
    }
    STDMETHODIMP Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }

    // IStream
    STDMETHODIMP Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *now) override {
        std::lock_guard<std::mutex> hold(mutex_);
        const LONGLONG from = origin == STREAM_SEEK_SET   ? 0
                              : origin == STREAM_SEEK_CUR ? (LONGLONG)at_
                              : origin == STREAM_SEEK_END ? (LONGLONG)bytes_->size()
                                                          : -1;
        if (from < 0) return STG_E_INVALIDFUNCTION;
        const LONGLONG to = from + move.QuadPart;
        if (to < 0) return STG_E_INVALIDFUNCTION;
        at_ = (ULONGLONG)to;
        if (now) now->QuadPart = at_;
        return S_OK;
    }
    STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP CopyTo(IStream *to, ULARGE_INTEGER wanted, ULARGE_INTEGER *read, ULARGE_INTEGER *written) override {
        if (!to) return STG_E_INVALIDPOINTER;
        std::lock_guard<std::mutex> hold(mutex_);
        const size_t left = at_ < bytes_->size() ? bytes_->size() - (size_t)at_ : 0;
        const ULONG n = (ULONG)std::min<ULONGLONG>({(ULONGLONG)left, wanted.QuadPart, (ULONGLONG)ULONG_MAX});
        ULONG put = 0;
        const HRESULT hr = n ? to->Write(bytes_->data() + at_, n, &put) : S_OK;
        at_ += put;
        if (read) read->QuadPart = put;
        if (written) written->QuadPart = put;
        return hr;
    }
    STDMETHODIMP Commit(DWORD) override { return S_OK; }
    STDMETHODIMP Revert() override { return S_OK; }
    STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    STDMETHODIMP Stat(STATSTG *stat, DWORD) override {
        if (!stat) return STG_E_INVALIDPOINTER;
        *stat = STATSTG{};
        stat->type = STGTY_STREAM;
        stat->cbSize.QuadPart = bytes_->size();
        stat->grfMode = STGM_READ;
        return S_OK;
    }
    STDMETHODIMP Clone(IStream **) override { return E_NOTIMPL; }

private:
    const std::shared_ptr<const std::vector<uint8_t>> bytes_;
    std::mutex mutex_;
    ULONGLONG at_ = 0;
};

}  // namespace app
