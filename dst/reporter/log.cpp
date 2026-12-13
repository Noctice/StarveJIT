#include "report.hpp"
#include <algorithm>
#include <regex>

using namespace std;

string LuaFault::reason() const
{
    string result = category.empty() ? "Lua runtime error" : category;
    if (!frames.empty()) {
        result += " at " + frames.front().location();
        // A shared game call site can be reached by several different mods.
        if (frames.front().file.find("scripts/") == 0) {
            for (const auto &f : frames) {
                if (f.file.find("workshop-") == 0) {
                    result += " via " + f.location();
                    break;
                }
            }
        }
    }
    return result;
}

void Diagnostics::record(const string &message)
{
    if (!history.empty() && history.back().message == message) {
        ++history.back().count;
        return;
    }
    if (history.size() == 64) history.erase(history.begin());
    history.push_back({stamp, message, 1});
}

void Diagnostics::finish_trace()
{
    if (collecting) {
        auto key = current.reason();
        auto found = find_if(pending.begin(), pending.end(), [&](const LuaFault &other) {
            return other.reason() == key;
        });
        if (found != pending.end()) {
            ++found->occurrences;
            if (current.frames.size() > found->frames.size())
                found->frames = move(current.frames);
        } else if (pending.size() < 8) {
            pending.push_back(move(current));
        }
    }
    current = {};
    collecting = false;
}

static bool public_label(const string &value)
{
    // Ignore control characters, account IDs and path-like or credential-like labels.
    static const regex private_text(R"([\\/:=@\x00-\x1f]|[0-9]{13}|KU_|OU_|sntry|password|token|secret)",
                                    regex::icase);
    return !regex_search(value, private_text);
}

void Diagnostics::parse(const string &line)
{
    if (line.empty() || line.size() > 1024) return;
    static const regex prefix(R"(^\[([0-9]{2,4}:[0-9]{2}:[0-9]{2})\]:\s*)");
    static const regex version(R"(^Version: ([0-9]{4,9})\s*$)");
    static const regex app(R"(^Steam AppBuildID: ([0-9]{1,12})\s*$)");
    static const regex mod(R"(^Loading mod: (workshop-[0-9]{6,12}|[a-zA-Z0-9_-]{1,64}) \((.{0,180})\) Version:\s*(.{0,64})$)");
    static const regex mod_version(R"(^\s*([vV]?[0-9]{1,6}(?:[.-][0-9]{1,6}){0,5}(?:-(?:beta|dev|rc)[0-9]{0,4})?)\s*$)");
    static const regex active(R"(^\[StarveJIT\] Active: StarveJIT ([0-9.]{1,24}) \([^)]*JIT=(ON|OFF))");
    static const regex companion_ver(R"(companion=([0-9.]{1,24})\))");
    static const regex assertion_site(R"(([a-zA-Z0-9_]{1,60}\.(?:cpp|c|h))\(([0-9]{1,7})\))");
    static const regex asset(R"(^(?:AnimationFile::LoadFile Failed to open |Error: Could not find file: |Could not load atlas )((?:anim|images|sound|minimap|bigportraits)/[a-zA-Z0-9_/-]{1,140}\.(?:zip|xml|tex|fsb|fev))\s*$)");
    static const regex frame(R"(^\s*(?:\[string ")?(?:\.\./mods/)?((?:scripts/|workshop-[0-9]{6,12}/|[a-zA-Z0-9_-]{1,64}/(?:scripts/|(?=modmain\.lua)))[a-zA-Z0-9_/-]{1,128}\.lua)(?:"\])?:([0-9]{1,7})[: ])");
    static const regex function_name(R"(in \([a-zA-Z]*\) ([a-zA-Z_][A-Za-z0-9_]{0,63}) \((?:Lua|main|C)\))");
    smatch m;
    bool stamped = regex_search(line, m, prefix);
    if (stamped) stamp = m[1];
    string body = stamped ? m.suffix().str() : line;
    if (body.find("LUA ERROR stack traceback:") == 0) {
        if (collecting) finish_trace();
        collecting = true;
        return;
    }
    if (stamped) finish_trace();
    if (stamped || collecting) {
        replace(body.begin(), body.end(), '\\', '/');
        if (regex_search(body, m, frame)) {
            Frame f{m[1], stoi(m[2]), {}};
            if (!stamped && regex_search(body, m, function_name) && public_label(m[1]))
                f.function = m[1];
            if (stamped) {
                for (auto category : {"attempt to index", "attempt to call", "attempt to perform arithmetic",
                                      "attempt to compare", "attempt to concatenate", "stack overflow",
                                      "not enough memory", "is not declared", "bad argument", "assertion failed"}) {
                    if (body.find(category) != string::npos) {
                        current.category = category;
                        break;
                    }
                }
            }
            // The first real frame is usually an echo of the error header.
            if (!current.frames.empty() && current.frames.back().location() == f.location()) {
                if (current.frames.back().function.empty()) current.frames.back().function = f.function;
            } else if (current.frames.size() < 48) {
                current.frames.push_back(move(f));
            }
            return;
        }
    }
    if (!stamped) return;
    if (regex_match(body, m, version)) {
        build = m[1];
        mods.clear();
        companion = "unknown";
    } else if (regex_match(body, m, app)) {
        steam_build = m[1];
    } else if (regex_match(body, m, mod)) {
        string id = m[1], name = m[2], field = m[3];
        bool workshop = id.find("workshop-") == 0;
        if (!workshop && !public_label(id)) return;
        auto value = regex_match(field, m, mod_version) ? m[1].str() : "unknown";
        if (id == "workshop-3853257361" || name == "StarveJIT") {
            companion = value;
            return;
        }
        if (mods.size() < 256 || mods.count(id))
            mods[id] = {value, workshop && public_label(name) ? name : ""};
    } else if (regex_search(body, m, active)) {
        engine = m[1];
        jit = m[2];
        if (regex_search(body, m, companion_ver)) companion = m[1];
    } else if (body.find("Threaded Renderer: ") == 0) {
        threaded_renderer = body.find("ENABLED") != string::npos ? "on" : "off";
    } else if (body.find("GL_RENDERER: ") == 0 && body.size() <= 180 && public_label(body.substr(13))) {
        renderer = body.substr(13);
    } else if (body.find("Assert failure") == 0) {
        assertion = regex_search(body, m, assertion_site)
            ? m[1].str() + ":" + m[2].str() : "unknown site";
    } else if (body.find(".dmp written") != string::npos) {
        dump_written = true;
    } else if (regex_match(body, m, asset)) {
        last_asset = m[1];
        record("Missing asset " + last_asset);
    } else {
        if (body.find("Reset() returning") == 0) ready = true;
        if (body.find("Online Server Started on port:") == 0 ||
            body.find("Lan Server Started on port:") == 0)
            session = role == "client" ? "self-hosted" : "dedicated";
        if (body.find("[Connect] Init client connection") == 0) {
            session = "joining";
            phase = "Connecting";
            record(phase);
        }
        if (body.find("Load FE") == 0 && role == "client") session = "menu";
        if (body.find("Shutting down") == 0) shutting_down = true;
        for (auto step : {"Starting Up", "LOADING LUA SUCCESS", "LOADING LUA", "Load FE: done", "Load FE",
                          "Loading world", "LOAD BE: done", "LOAD BE", "Reset() returning",
                          "Starting Dedicated Server Game", "Begin Session", "Loading Nav Grid",
                          "MiniMapComponent::AddAtlas", "Deserializing tile data",
                          "WorldSim::SimThread::Main() complete", "Movement prediction enabled",
                          "Sim paused", "Sim unpaused", "Shutting down"}) {
            if (body.find(step) == 0) {
                phase = step;
                record(phase);
                break;
            }
        }
    }
}
