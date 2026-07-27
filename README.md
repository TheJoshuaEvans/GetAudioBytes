# GetAudioBytes

A small native Windows DLL that captures whatever audio is currently playing
on the default output device (WASAPI loopback - system-wide audio, not the
microphone) and hands it back as plain float samples through a minimal
`extern "C"` API.

## Why this exists

It was built to unblock a Unity project that needed system-audio capture for
a music visualizer. The obvious approach - a managed WASAPI wrapper like
[NAudio](https://github.com/naudio/NAudio) called directly from C# - turned
out to be fundamentally unreliable inside Unity's embedded Mono runtime:
identical code capturing identical formats from the identical device
succeeded immediately in a plain .NET console app and failed with
`AUDCLNT_E_UNSUPPORTED_FORMAT` every time inside the Unity Editor. This is a
known class of problem - managed COM interop doesn't work reliably in
Unity's Mono, and Unity has marked related issues "won't fix."

GetAudioBytes does the WASAPI/COM work entirely in native code, so nothing
but plain integers and float pointers ever crosses into managed code. That's
the same interop path every native Unity plugin already uses reliably.

It has no Unity dependency - it's just a Windows DLL, usable from anything
that can P/Invoke or `LoadLibrary` a native library.

## API

```c
int          GAB_Start(void);                                    // 0 = success
void         GAB_Stop(void);
int          GAB_GetLatestSamples(float* buffer, int maxSamples); // peeks the most recent window, interleaved
int          GAB_DrainSamples(float* buffer, int maxSamples);     // consumes samples once, for continuous playback
int          GAB_GetSampleRate(void);
int          GAB_GetChannelCount(void);
unsigned int GAB_GetMillisecondsSinceLastData(void);              // for silence/stall detection
unsigned int GAB_GetLastErrorCode(void);                          // HRESULT of the last failure
```

Deliberately polling-based rather than callback-based - call
`GAB_GetLatestSamples` once per frame/tick from whatever thread you like.
No callback ever crosses the native/managed boundary. `GAB_GetLatestSamples`
is a peek (not a drain), so repeated calls return overlapping windows of
whatever's most recently arrived - the right shape for fixed-size FFT
windows. `GAB_DrainSamples` is the other shape: a true consuming read that
advances its own cursor so each sample comes back exactly once, for callers
streaming continuous playback (e.g. feeding a Unity `AudioClip`'s
`PCMReaderCallback`) instead of taking FFT snapshots. Use
`GAB_GetMillisecondsSinceLastData` to tell "quiet" apart from
"stalled", since loopback capture simply stops delivering packets when the
system goes silent.

## Building

Requires CMake and MSVC (Visual Studio 2022 Build Tools or full IDE).

```
cmake -B build -A x64
cmake --build build --config Release
```

Produces `build/Release/GetAudioBytes.dll` and a `console_test.exe` example
that captures a few seconds of system audio and prints the running RMS
level - useful for confirming capture works before wiring it into anything
else.

## Using from Unity / C#

Drop `GetAudioBytes.dll` into `Assets/Plugins/x86_64/` and declare the
functions with `CallingConvention = CallingConvention.Cdecl` - this matters,
since the default marshaling convention silently corrupts the stack instead
of failing cleanly:

```csharp
[DllImport("GetAudioBytes", CallingConvention = CallingConvention.Cdecl)]
static extern int GAB_Start();
```

Always call `GAB_Stop()` explicitly (e.g. from `OnDestroy`/`OnApplicationQuit`)
before the Editor or Player process exits, rather than relying on the DLL
being torn down for you - stopping the capture thread cleanly requires
joining it, and that's only safe to do while your own code is still in
control, not during implicit process/DLL teardown.

That said, this is only about a clean process exit - it's not a requirement
for correctness in between. The native side is a single global session that
outlives Unity's managed domain (a domain reload doesn't unload this DLL),
so it doesn't matter if the C# wrapper is destroyed and recreated without
ever routing a `GAB_Stop()` call through - including after the underlying
capture died on its own (default device changed, another app grabbed
exclusive mode, etc.). The next `GAB_Start()` detects and cleans up a dead
session automatically rather than getting permanently stuck reporting busy.

## License

MIT - see [LICENSE](LICENSE).
