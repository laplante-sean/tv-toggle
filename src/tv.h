// Talking to the TV over the network. PC graphics cards can't send HDMI-CEC commands, so this is the
// only way to find out whether the TV is really on, and to turn it on.
//
// Sony BRAVIA sets answer "are you on?" to anyone on the home network. Turning on, turning off and
// changing input need the pre-shared key set on the TV. Without a key, a Wake-on-LAN packet can
// still turn it on if "Remote start" is enabled there.
#pragma once
#include <string>
#include <vector>

enum class TvPower { On, Standby, NoAnswer };
enum class TvKey { Accepted, Rejected, NoAnswer };

struct FoundTv {
    std::wstring address, model;
};

TvPower QueryTvPower(const std::wstring& address);
std::wstring QueryTvModel(const std::wstring& address);

// Also reports whether the TV's Remote start (Wake-on-LAN) setting is on.
TvKey CheckTvKey(const std::wstring& address, const std::wstring& key, bool* remoteStart);

bool SetTvPower(const std::wstring& address, const std::wstring& key, bool on);
bool SetTvInput(const std::wstring& address, const std::wstring& key, int hdmiPort);
bool IsTvOnInput(const std::wstring& address, const std::wstring& key, int hdmiPort);

// The hardware address is what a sleeping TV listens for. It can only be read while the TV answers.
std::wstring ReadMac(const std::wstring& address);
bool WakeOnLan(const std::wstring& mac, const std::wstring& address);

// False if this PC has lost its own connection, in which case silence says nothing about the TV.
bool IsOnSameNetwork(const std::wstring& address);

// Takes about three seconds.
std::vector<FoundTv> FindTvs();
