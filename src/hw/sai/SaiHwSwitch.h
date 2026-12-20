#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "hw/HwSwitch.h"
#include "hw/Platform.h"
#include "hw/sai/Programmer.h"
#include "hw/sai/SaiContext.h"

namespace sd::hw {

struct SaiConfig {
    std::map<std::string, std::string> profile;  // passed to sai_api_initialize
    std::string srcMac = "00:11:22:33:44:55";
    Capabilities caps;
    std::map<std::string, std::string> programmers;  // feature -> implementation, default "standard"

    static SaiConfig fromPlatform(const Platform& p);
};

struct PortOperEvent {
    std::string port;
    bool up = false;
};

class StandardRouteProgrammer;
class StandardPortProgrammer;

// Programs the core's objects through the SAI C API in-process, dispatching
// each object type to its feature's programmer. Linked against libsaivs for
// development and tests; the vendor libsai drops in unchanged.
class SaiHwSwitch : public HwSwitch {
public:
    explicit SaiHwSwitch(SaiConfig cfg);
    ~SaiHwSwitch() override;

    Status init();
    ApplyResult apply(const core::StateDelta& delta) override;
    const Capabilities& capabilities() const override { return cfg_.caps; }
    Status verifyRoute(const core::Route& expected, std::string& difference) const override;
    Status queueStats(const std::string& port, uint32_t index, QueueStats& out) const override;

    // Port oper status notifications arrive on a SAI thread. They are queued
    // and notify() is called; the owner then calls processPortEvents() from
    // its own thread, which mirrors them onto the host interfaces.
    void setEventNotifier(std::function<void()> notify);
    std::vector<PortOperEvent> processPortEvents();

    std::map<std::string, sai_object_id_t> ports() const { return ctx_.portNames(); }
    sai_object_id_t switchId() const { return ctx_.switchId; }
    sai_object_id_t oidOf(core::ObjectType t, const std::string& key) const { return ctx_.oidOf(t, key); }
    const SaiContext& context() const { return ctx_; }
    SaiContext& context() { return ctx_; }
    std::string dump() const;

    // Read-back helpers for tests and debugging.
    sai_status_t routeNextHop(const std::string& prefix, sai_object_id_t& nextHop) const;
    sai_status_t groupMemberCount(const std::string& groupKey, uint32_t& count) const;

private:
    Status initSwitch();
    Status apply(const core::Change& c);
    static void onPortState(uint32_t count, const sai_port_oper_status_notification_t* data);

    SaiConfig cfg_;
    mutable SaiContext ctx_;
    bool initialized_ = false;
    std::vector<std::unique_ptr<Programmer>> programmers_;
    std::array<Programmer*, core::kObjectTypeCount> byType_{};
    StandardRouteProgrammer* route_ = nullptr;
    StandardPortProgrammer* port_ = nullptr;

    std::mutex eventsMutex_;
    std::vector<std::pair<sai_object_id_t, bool>> events_;
    std::function<void()> notify_;
};

}  // namespace sd::hw
