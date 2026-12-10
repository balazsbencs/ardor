#include "audio/PreviewSession.h"
#include "preset/PresetStore.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>

using Json = nlohmann::json;
void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

int main()
{
  const auto root = std::filesystem::temp_directory_path() / ("ardor-preview-" + std::to_string(getpid()));
  try {
    ardor::Preset preset;
    preset.name = "Preview";
    ardor::PresetStore store(root);
    auto revision = store.save({0, 0}, preset);
    ardor::PedalEngine engine;
    ardor::EngineLoadOptions options;
    std::string error;
    require(ardor::applyPreset(engine, preset, root, options, error), error.c_str());
    engine.setSafetyLimiterEnabled(false);
    ardor::PreviewSession session(root, options);
    session.poll(engine, preset, revision, 0, 0, 0, "");
    auto connectClient = [&] {
      const int client = socket(AF_UNIX, SOCK_STREAM, 0);
      sockaddr_un address{};
      address.sun_family = AF_UNIX;
      const auto name = (root / "runtime/preview.sock").string();
      std::copy(name.begin(), name.end(), address.sun_path);
      require(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "connect IPC");
      fcntl(client, F_SETFL, O_NONBLOCK);
      return client;
    };
    auto* currentEngine = &engine;
    std::vector<ardor::PresetSceneTarget> performance;
    int client = connectClient();
    auto request = [&](Json message) {
      message["requestId"] = "request";
      const auto data = message.dump() + "\n";
      require(send(client, data.data(), data.size(), 0) == static_cast<ssize_t>(data.size()), "write IPC");
      std::string reply;
      for (int i = 0; i < 200; ++i) {
        session.poll(*currentEngine, preset, revision, 0, 0, 0, "", performance);
        char buffer[8192];
        const auto count = recv(client, buffer, sizeof(buffer), 0);
        if (count > 0) reply.append(buffer, static_cast<std::size_t>(count));
        if (reply.find('\n') != std::string::npos) return Json::parse(reply);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      throw std::runtime_error("IPC response timed out");
    };
    const auto hello = request({{"type", "hello"}});
    auto stale = request({{"type", "begin"}, {"activationId", "stale"}, {"revision", revision}, {"bank", 0}, {"slot", 0}});
    require(stale["code"] == "stale_activation", "stale activation accepted");
    auto begin = request({{"type", "begin"}, {"activationId", hello["activationId"]},
                          {"revision", revision}, {"bank", 0}, {"slot", 0}});
    require(begin["type"] == "started", begin.dump().c_str());
    auto envelope = [&](std::string type) {
      return Json{{"type", type}, {"sessionId", begin["sessionId"]}, {"activationId", hello["activationId"]}};
    };
    auto candidate = ardor::toJson(preset);
    candidate["global"]["outputGainDb"] = -12;
    auto update = envelope("update");
    update["sequence"] = 1;
    update["preset"] = candidate;
    require(request(update)["type"] == "applied", "preview rejected");
    require(request(update)["type"] == "applied", "duplicate update rejected");
    auto output = [&] {
      float result = 0;
      for (int i = 0; i < 10000; ++i) result = engine.process(0.1f).first;
      return result;
    };
    require(std::fabs(output() - 0.1f * std::pow(10.0f, -12.0f / 20)) < 0.0001f, "gain was not audible");
    require(preset.global.outputGainDb == 0, "preview mutated authored baseline");
    auto invalid = update;
    invalid["sequence"] = 2;
    invalid["preset"]["routing"] = "invalid";
    require(request(invalid)["type"] == "error", "invalid draft accepted");
    // Rejected input restores the baseline.
    session.poll(engine, preset, revision, 0, 0, 0, "");
    require(std::fabs(output() - 0.1f) < 0.0001f, "invalid draft failed to restore");
    close(client);
    session.poll(engine, preset, revision, 0, 0, 0, "");
    client = connectClient();
    const auto hello2 = request({{"type", "hello"}});
    begin = request({{"type", "begin"}, {"activationId", hello2["activationId"]},
                     {"revision", revision}, {"bank", 0}, {"slot", 0}});
    update = envelope("update");
    update["sequence"] = 1;
    update["preset"] = candidate;
    require(request(update)["type"] == "applied", "second preview rejected");
    const auto saved = ardor::presetFromJson(candidate);
    revision = store.save({0, 0}, saved);
    auto checkpoint = envelope("checkpoint");
    checkpoint["sequence"] = 1;
    checkpoint["revision"] = revision;
    require(request(checkpoint)["type"] == "checkpointed", "checkpoint failed");
    require(request(envelope("stop"))["type"] == "stopped", "stop failed");
    require(std::fabs(output() - 0.1f * std::pow(10.0f, -12.0f / 20)) < 0.0001f, "stop undid saved preview");
    close(client);
    session.poll(engine, preset, revision, 0, 0, 0, "");
    client = connectClient();
    const auto ready3 = request({{"type", "hello"}});
    begin = request({{"type", "begin"}, {"activationId", ready3["activationId"]},
                     {"revision", revision}, {"bank", 0}, {"slot", 0}});
    update = envelope("update");
    update["sequence"] = 1;
    candidate["global"]["outputGainDb"] = -24;
    update["preset"] = candidate;
    require(request(update)["type"] == "applied", "lease preview rejected");
    std::this_thread::sleep_for(std::chrono::milliseconds(5100));
    session.poll(engine, preset, revision, 0, 0, 0, "");
    require(!session.active(), "preview lease did not expire");
    require(std::fabs(output() - 0.1f * std::pow(10.0f, -12.0f / 20)) < 0.0001f, "lease expiry undid saved checkpoint");
    close(client);

    // Numeric controls include sparse defaults, bounds, and existing scene ownership.
    ardor::Preset effects;
    effects.version = 4;
    effects.name = "Scenes";
    ardor::PresetBlock delay;
    delay.sceneBypass = ardor::PresetSceneBypassPolicy::LetRing;
    delay.id = "delay";
    delay.type = "delay";
    delay.params = {{"mode", "digital"}, {"mix", 0.2f}};
    effects.blocks.push_back(delay);
    effects.sceneSet.emplace();
    effects.sceneSet->defaultSceneId = "scene-0";
    for (std::size_t index = 0; index < 4; ++index) {
      auto& scene = effects.sceneSet->scenes[index];
      scene.id = "scene-" + std::to_string(index);
      scene.name = scene.id;
      scene.targets.push_back({ardor::PresetSceneTargetType::Parameter, "delay", "mix", {}, 0.2f});
    }
    ardor::Preset parallel;
    parallel.version = 2;
    parallel.name = "Dual Rig";
    ardor::PresetBlock rig;
    rig.id = "rig";
    rig.type = "dualRig";
    auto child = delay;
    child.sceneBypass = ardor::PresetSceneBypassPolicy::Cut;
    rig.lanes[0].push_back(child);
    child.id = "right-delay";
    rig.lanes[1].push_back(child);
    parallel.blocks.push_back(rig);
    ardor::PreviewPreset parallelCatalog(parallel, root);
    auto parallelBefore = parallelCatalog.normalize(parallel);
    auto parallelAfter = parallelBefore;
    parallelAfter["blocks"][0]["lanes"]["left"]["blocks"][0]["params"]["mix"] = 0.6f;
    error.clear();
    require(parallelCatalog.validate(parallelBefore, parallelAfter, error), "Dual Rig preview rejected");
    ardor::PreviewPreset catalog(effects, root);
    auto before = catalog.normalize(effects);
    auto changed = before;
    changed["sceneSet"]["scenes"][0]["targets"][0]["value"] = 0.7f;
    error.clear();
    require(catalog.validate(before, changed, error), error.c_str());
    auto unsupported = changed;
    unsupported["blocks"][0]["asset"] = "different.wav";
    require(!catalog.validate(before, unsupported, error), "asset replacement was admitted");
    auto outOfRange = changed;
    outOfRange["sceneSet"]["scenes"][0]["targets"][0]["value"] = 10;
    require(!catalog.validate(before, outOfRange, error), "out of range scene parameter admitted");
    ardor::PedalEngine sceneEngine;
    error.clear();
    require(ardor::applyPreset(sceneEngine, effects, root, options, error), error.c_str());
    const auto changedPreset = ardor::presetFromJson(changed);
    require(catalog.apply(sceneEngine, effects, changedPreset, 0, error), error.c_str());
    for (int i = 0; i < 128; ++i) sceneEngine.process(0.1f);
    sceneEngine.requestSceneValueSnapshot();
    for (int i = 0; i < 128; ++i) sceneEngine.process(0.1f);
    std::uint64_t serial = 0;
    std::vector<float> values;
    require(sceneEngine.tryReadSceneValueSnapshot(serial, values), "scene snapshot unavailable");
    require(values.size() == 1 && std::fabs(values[0] - 0.7f) < 0.001f, "scene preview was not audible");
    require(catalog.apply(sceneEngine, changedPreset, effects, 0, error), error.c_str());

    // Starting after a controller override preserves its effective target.
    currentEngine = &sceneEngine;
    preset = effects;
    revision = store.save({0, 0}, effects);
    performance = {{ardor::PresetSceneTargetType::Parameter, "delay", "mix", {}, 0.6f}};
    require(sceneEngine.tryOverrideSceneTarget(0, 0.6f), "seed controller override");
    session.poll(sceneEngine, preset, revision, 0, 0, 0, "", performance);
    client = connectClient();
    const auto sceneHello = request({{"type", "hello"}});
    require(sceneHello["activationId"] != hello["activationId"], "activation identity was reused");
    begin = request({{"type", "begin"}, {"activationId", sceneHello["activationId"]},
                     {"revision", revision}, {"bank", 0}, {"slot", 0}});
    require(begin["type"] == "started", begin.dump().c_str());
    auto sceneUpdate = Json{{"type", "update"}, {"activationId", sceneHello["activationId"]},
                            {"sessionId", begin["sessionId"]}, {"sequence", 1}, {"preset", changed}};
    require(request(sceneUpdate)["type"] == "applied", "scene update rejected");
    auto sceneStop = Json{{"type", "stop"}, {"activationId", sceneHello["activationId"]},
                          {"sessionId", begin["sessionId"]}};
    require(request(sceneStop)["type"] == "stopped", "scene stop rejected");
    for (int i = 0; i < 128; ++i) sceneEngine.process(0.1f);
    sceneEngine.requestSceneValueSnapshot();
    for (int i = 0; i < 128; ++i) sceneEngine.process(0.1f);
    require(sceneEngine.tryReadSceneValueSnapshot(serial, values), "restored scene snapshot unavailable");
    require(std::fabs(values[0] - 0.6f) < 0.001f, "stop erased the controller override");
    close(client);

    std::filesystem::remove_all(root);
    std::cout << "Live preview lifecycle passed\n";
    return 0;
  } catch (const std::exception& exception) {
    std::cerr << exception.what() << "\n";
    std::filesystem::remove_all(root);
    return 1;
  }
}
