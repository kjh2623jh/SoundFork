#pragma once

namespace soundfork::capture {

inline constexpr wchar_t kRelayStopEventName[] =
    L"Local\\SoundFork.DiscordRelay.Stop.v1";
inline constexpr wchar_t kRelaySingletonName[] =
    L"Local\\SoundFork.DiscordRelay.Singleton.v1";
inline constexpr wchar_t kRelayOutputReadyEventName[] =
    L"Local\\SoundFork.DiscordRelay.OutputReady.v1";
inline constexpr int kRelayAlreadyRunning = 10;
inline constexpr int kRelayControlFailed = 11;

}  // namespace soundfork::capture
