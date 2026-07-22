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
    if (capturing_.load()) return 0;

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
    CloseHandle(readyEvent_);
    readyEvent_ = nullptr;

    if (waitResult != WAIT_OBJECT_0) {
        // The thread never signaled readiness within the timeout - it's
        // presumably stuck in a blocking COM call before ever reaching its
        // own stopRequested_ check, so joining here could hang just as long.
        // Detach and let it die on its own rather than trading one hang for
        // another; capturing_ is still false so Start() correctly reports
        // failure.
        stopRequested_ = true;
        if (thread_.joinable()) thread_.detach();
        lastError_ = static_cast<unsigned int>(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return -1;
    }

    if (!capturing_.load()) {
        if (thread_.joinable()) thread_.join();
        return -1;
    }

    return 0;
}

void WasapiLoopbackCapture::Stop() {
    if (!thread_.joinable()) return;
    stopRequested_ = true;
    thread_.join();
    capturing_ = false;
}

size_t WasapiLoopbackCapture::GetLatestSamples(float* destination, size_t maxSamples) {
    return ringBuffer_.ReadLatest(destination, maxSamples);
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

    {
        std::vector<float> silence;

        while (!stopRequested_.load()) {
            DWORD waitResult = WaitForSingleObject(bufferEvent, 500);
            if (stopRequested_.load()) break;
            if (waitResult != WAIT_OBJECT_0) continue;

            UINT32 packetLength = 0;
            hr = captureClient->GetNextPacketSize(&packetLength);
            if (FAILED(hr)) break;

            while (packetLength != 0) {
                BYTE* data = nullptr;
                UINT32 numFrames = 0;
                DWORD flags = 0;

                hr = captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
                if (FAILED(hr)) break;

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
                if (FAILED(hr)) break;

                hr = captureClient->GetNextPacketSize(&packetLength);
                if (FAILED(hr)) break;
            }
        }
    }

    audioClient->Stop();
    if (mmcssHandle) AvRevertMmThreadCharacteristics(mmcssHandle);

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
