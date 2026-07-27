#include "wasapi_loopback_capture.h"

#include <avrt.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

namespace gab {

namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT, hardcoded to avoid pulling in ksmedia.h
// (and the INITGUID dance that comes with it) for one well-known constant.
constexpr GUID kSubTypeIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};

// Custom sentinel for "the device's mix format wasn't float", which has no
// natural HRESULT of its own.
constexpr HRESULT kErrorUnexpectedFormat = 0xA0000001;

bool IsFloatFormat(const WAVEFORMATEX* fmt) {
    // Bit depth matters here, not just the tag/subtype: downstream code
    // reinterpret_casts capture buffers straight to `const float*` (4 bytes
    // per sample). WAVE_FORMAT_IEEE_FLOAT technically permits other widths
    // (e.g. 64-bit double), which would silently misinterpret every sample
    // without this check - real WASAPI shared-mode mix formats are always
    // 32-bit float in practice, but nothing stops a future/odd driver from
    // reporting otherwise.
    if (fmt->wBitsPerSample != 32) return false;
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        return IsEqualGUID(ext->SubFormat, kSubTypeIeeeFloat);
    }
    return false;
}

} // namespace

WasapiLoopbackCapture::WasapiLoopbackCapture() = default;

WasapiLoopbackCapture::~WasapiLoopbackCapture() {
    Stop();
}

int WasapiLoopbackCapture::Start() {
    std::lock_guard<std::mutex> lock(controlMutex_);

    if (capturing_.load()) return 0;

    if (thread_.joinable()) {
        // capturing_ is false but a thread object is still sitting here in
        // one of two very different situations, and treating them the same
        // would leave capture permanently bricked:
        //
        //  1. A previous Start() timed out while WASAPI init was merely slow,
        //     and that thread is still genuinely out there running it.
        //  2. A previous session's thread already ran to completion entirely
        //     on its own - e.g. CaptureThreadMain hit a runtime failure
        //     (default device changed/removed, another app stole exclusive
        //     mode, session invalidated) - and nobody has called Stop() to
        //     reap it since. This is expected to happen without any caller
        //     action: Unity can null out and regenerate the managed wrapper
        //     around this DLL (domain reload, script recompile) without ever
        //     routing a Stop() call to the native side first.
        //
        // A zero-timeout wait on the OS thread handle tells these apart
        // without blocking: WAIT_OBJECT_0 means the thread has already
        // exited, so it's safe to reap right here and fall through to start
        // fresh. Anything else means case 1 - keep refusing with ERROR_BUSY
        // rather than racing a second capture thread into existence on top
        // of a still-running one.
        if (WaitForSingleObject(thread_.native_handle(), 0) != WAIT_OBJECT_0) {
            lastError_ = static_cast<unsigned int>(HRESULT_FROM_WIN32(ERROR_BUSY));
            return -1;
        }

        thread_.join();
        // Purge whatever the dead session left behind, same as Stop() does -
        // otherwise stale pre-failure audio would leak into the new session
        // as soon as capturing_ goes true again.
        ringBuffer_.Reset();

        // If the thread we just reaped belongs to a Start() that previously
        // timed out (see the ERROR_TIMEOUT branch below), readyEvent_ was
        // deliberately left open back then in case the thread signaled it
        // later - and it did, or this thread couldn't have finished. Now
        // that it's joined, that handle is guaranteed done being touched, so
        // it's ours to close. Skipping this would leak one HANDLE every time
        // this reap path fires: the CreateEventW() a few lines down
        // overwrites readyEvent_ unconditionally, and it's the only member
        // holding a reference to the old one.
        if (readyEvent_) {
            CloseHandle(readyEvent_);
            readyEvent_ = nullptr;
        }
    }

    stopRequested_ = false;
    lastError_ = 0;
    readyEvent_ = CreateEventW(nullptr, /*manualReset=*/TRUE, FALSE, nullptr);
    if (!readyEvent_) {
        lastError_ = static_cast<unsigned int>(HRESULT_FROM_WIN32(GetLastError()));
        return -1;
    }

    thread_ = std::thread(&WasapiLoopbackCapture::CaptureThreadMain, this);

    // Manual-reset event: stays signaled even if CaptureThreadMain calls
    // SetEvent before we reach WaitForSingleObject, so there's no missed-
    // signal race here. Timeout is a safety net against a hung thread.
    DWORD waitResult = WaitForSingleObject(readyEvent_, 5000);

    if (waitResult != WAIT_OBJECT_0) {
        // The thread never signaled readiness within the timeout. It might
        // be genuinely stuck, or its WASAPI init calls might just be slow -
        // there's no way to tell from here, and no way to cancel a COM call
        // that's already in flight. Report failure now, but deliberately do
        // NOT detach the thread or close readyEvent_ here: the thread may
        // still read/signal that handle later (in the fail() lambda below,
        // or right before entering its capture loop), and closing it out
        // from under it would mean signaling a HANDLE value Windows may
        // have already recycled for something unrelated. Detaching would
        // also make the thread permanently unreachable if it does go on to
        // succeed. Leaving thread_ joinable means a later Stop() can still
        // join it (blocking until whatever it was doing resolves), and the
        // thread_.joinable() check above stops a later Start() from racing
        // a second thread into existence in the meantime.
        stopRequested_ = true;
        lastError_ = static_cast<unsigned int>(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return -1;
    }

    // Past this point the capture thread is guaranteed done touching
    // readyEvent_ - it only ever signals it once, either here or from a
    // setup failure - so it's safe to close now.
    CloseHandle(readyEvent_);
    readyEvent_ = nullptr;

    if (!capturing_.load()) {
        // Setup failed synchronously (fail() ran and signaled readyEvent_
        // before the timeout above could fire). The thread is already
        // returning; join it now so thread_ goes back to non-joinable and a
        // future Start() can proceed normally.
        thread_.join();
        return -1;
    }

    return 0;
}

void WasapiLoopbackCapture::Stop() {
    std::lock_guard<std::mutex> lock(controlMutex_);

    if (!thread_.joinable()) return;
    stopRequested_ = true;
    thread_.join();
    capturing_ = false;

    // The capture thread is guaranteed done writing at this point (we just
    // joined it), so it's safe to drop whatever's left in the buffer here.
    // Without this, a session stopped with unread samples still pending
    // would leak them into the next session - GAB_GetLatestSamples/
    // GAB_DrainSamples would hand back stale audio from before this Stop()
    // instead of the "0 samples, nothing captured yet" their docs promise.
    ringBuffer_.Reset();

    // If a prior Start() timed out, readyEvent_ was deliberately left open
    // (see the comment in Start()). Now that the thread has fully returned,
    // it's guaranteed to never touch that handle again, so it's ours to
    // close.
    if (readyEvent_) {
        CloseHandle(readyEvent_);
        readyEvent_ = nullptr;
    }
}

size_t WasapiLoopbackCapture::GetLatestSamples(float* destination, size_t maxSamples) {
    // A runtime failure mid-capture (see CaptureThreadMain) clears capturing_
    // without going through Stop(), so ringBuffer_.Reset() won't have run
    // yet - check capturing_ directly rather than relying on the buffer
    // being empty, so this reliably returns 0 exactly when the docs promise
    // it, not just after someone happens to call Stop().
    if (!capturing_.load()) return 0;
    return ringBuffer_.ReadLatest(destination, maxSamples);
}

size_t WasapiLoopbackCapture::DrainSamples(float* destination, size_t maxSamples) {
    if (!capturing_.load()) return 0;
    return ringBuffer_.Drain(destination, maxSamples);
}

unsigned int WasapiLoopbackCapture::GetMillisecondsSinceLastData() const {
    ULONGLONG last = lastDataTickMs_.load();
    if (last == 0) return static_cast<unsigned int>(-1);
    return static_cast<unsigned int>(GetTickCount64() - last);
}

void WasapiLoopbackCapture::CaptureThreadMain() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool comInitialized = SUCCEEDED(hr); // S_FALSE (already initialized) still counts as success

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* audioClient = nullptr;
    IAudioCaptureClient* captureClient = nullptr;
    WAVEFORMATEX* mixFormat = nullptr;
    HANDLE bufferEvent = nullptr;
    HANDLE mmcssHandle = nullptr;

    auto fail = [&](HRESULT code) {
        lastError_ = static_cast<unsigned int>(code);
        capturing_ = false;
        SetEvent(readyEvent_);
    };

    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                           __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void**>(&audioClient));
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    hr = audioClient->GetMixFormat(&mixFormat);
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    if (!IsFloatFormat(mixFormat)) {
        fail(kErrorUnexpectedFormat);
        goto cleanup;
    }

    bufferEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!bufferEvent) { fail(HRESULT_FROM_WIN32(GetLastError())); goto cleanup; }

    hr = audioClient->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        /*bufferDuration, 100-ns units, 200ms*/ 200 * 10000,
        0,
        mixFormat,
        nullptr);
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    hr = audioClient->SetEventHandle(bufferEvent);
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    hr = audioClient->GetService(__uuidof(IAudioCaptureClient),
                                  reinterpret_cast<void**>(&captureClient));
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    sampleRate_ = static_cast<int>(mixFormat->nSamplesPerSec);
    channelCount_ = mixFormat->nChannels;

    hr = audioClient->Start();
    if (FAILED(hr)) { fail(hr); goto cleanup; }

    {
        DWORD taskIndex = 0;
        mmcssHandle = AvSetMmThreadCharacteristicsW(L"Audio", &taskIndex);
        // Best-effort - a null handle just means no priority boost, not fatal.
    }

    capturing_ = true;
    lastError_ = 0;
    SetEvent(readyEvent_);

    bool runtimeFailure = false;
    {
        std::vector<float> silence;

        while (!stopRequested_.load()) {
            DWORD waitResult = WaitForSingleObject(bufferEvent, 500);
            if (stopRequested_.load()) break;
            if (waitResult != WAIT_OBJECT_0) continue;

            UINT32 packetLength = 0;
            hr = captureClient->GetNextPacketSize(&packetLength);
            if (FAILED(hr)) { runtimeFailure = true; break; }

            while (packetLength != 0) {
                BYTE* data = nullptr;
                UINT32 numFrames = 0;
                DWORD flags = 0;

                hr = captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
                if (FAILED(hr)) { runtimeFailure = true; break; }

                size_t sampleCount = static_cast<size_t>(numFrames) * channelCount_.load();

                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    // pData can be null/stale for silent packets - write zeros instead.
                    if (silence.size() < sampleCount) silence.resize(sampleCount, 0.0f);
                    ringBuffer_.Write(silence.data(), sampleCount);
                } else {
                    ringBuffer_.Write(reinterpret_cast<const float*>(data), sampleCount);
                }

                lastDataTickMs_ = GetTickCount64();

                hr = captureClient->ReleaseBuffer(numFrames);
                if (FAILED(hr)) { runtimeFailure = true; break; }

                hr = captureClient->GetNextPacketSize(&packetLength);
                if (FAILED(hr)) { runtimeFailure = true; break; }
            }
            if (runtimeFailure) break;
        }
    }

    audioClient->Stop();
    if (mmcssHandle) AvRevertMmThreadCharacteristics(mmcssHandle);

    // Whether we got here via stopRequested_ or a runtime failure, the
    // thread is about to exit either way - capturing_ must reflect that so
    // a dead capture doesn't masquerade as a live one forever (Stop() also
    // sets this after join(), but that only runs if someone actually calls
    // Stop(); a failure nobody asked for otherwise leaves capturing_ stuck
    // true and Start() a permanent no-op). On a genuine runtime failure,
    // also record it so GAB_GetLastErrorCode() reflects why capture died
    // instead of staying at the stale 0 from the successful start.
    capturing_ = false;
    if (runtimeFailure) {
        lastError_ = static_cast<unsigned int>(hr);
    }

cleanup:
    if (captureClient) captureClient->Release();
    if (audioClient) audioClient->Release();
    if (device) device->Release();
    if (enumerator) enumerator->Release();
    if (mixFormat) CoTaskMemFree(mixFormat);
    if (bufferEvent) CloseHandle(bufferEvent);
    if (comInitialized) CoUninitialize();
}

} // namespace gab
