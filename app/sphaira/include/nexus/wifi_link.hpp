// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <cstdint>
namespace nexus::wifi {
void Poll();                       // Polled from the app loop while the console is awake.
bool BeginPairing();
void CancelPairing();
bool Paired();
bool Forget();
std::string PairingHint();
bool WantsLibrary();
void SetServing(bool);
void StopAcceptingTransfers();
void CloseLibrary();
void PauseReconnect(bool pause);
void Shutdown();
using Read = std::function<int(void*,size_t)>;
using Send = std::function<bool(const void*,size_t)>;
bool Transfer(std::string_view op,std::string_view path,uint64_t size,const Read&,const Send&);
}
