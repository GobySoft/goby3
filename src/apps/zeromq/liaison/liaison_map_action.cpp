// Copyright 2026:
//   GobySoft, LLC (2013-)
//   Community contributors (see AUTHORS file)
// File authors:
//   Toby Schneider <toby@gobysoft.org>
//
//
// This file is part of the Goby Underwater Autonomy Project Binaries
// ("The Goby Binaries").
//
// The Goby Binaries are free software: you can redistribute them and/or modify
// them under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 2 of the License, or
// (at your option) any later version.
//
// The Goby Binaries are distributed in the hope that they will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Goby.  If not, see <http://www.gnu.org/licenses/>.

#include <regex>     // for regex, sregex_iterator
#include <stdexcept> // for runtime_error

#include <dccl/dynamic_protobuf_manager.h> // for DynamicProtobufManager
#include <google/protobuf/io/tokenizer.h>  // for ErrorCollector
#include <google/protobuf/text_format.h>   // for TextFormat

#include "liaison_map_action.h"

using Where = goby::apps::zeromq::protobuf::ProtobufMapConfig::Action::Where;

namespace
{
const std::regex& value_pattern()
{
    static const std::regex pattern{R"(\$\(([A-Za-z_]+)\))"};
    return pattern;
}

class ParseErrors : public google::protobuf::io::ErrorCollector
{
  public:
    void AddError(int line, google::protobuf::io::ColumnNumber column,
                  const std::string& message) override
    {
        if (text.empty())
            text = "line " + std::to_string(line + 1) + " column " + std::to_string(column + 1) +
                   ": " + message;
    }
    std::string text;
};
} // namespace

std::set<std::string> goby::apps::zeromq::MapAction::values_for(Config::Where where)
{
    std::set<std::string> values{"TIME", "PLATFORM", "POINTS"};
    switch (where)
    {
        case Config::BUTTON: break;
        case Config::ENTITY_MENU: values.insert("NAME"); [[fallthrough]];
        case Config::MAP_MENU: values.insert({"LAT", "LON", "XPOS", "YPOS"}); break;
    }
    return values;
}

std::string goby::apps::zeromq::MapAction::substitute(const std::string& text,
                                                      const ActionValues& values)
{
    std::string out;
    auto last = text.cbegin();
    for (std::sregex_iterator it(text.begin(), text.end(), value_pattern()), end; it != end; ++it)
    {
        const auto name = (*it)[1].str();
        auto value = values.find(name);
        if (value == values.end())
            throw std::runtime_error("$(" + name + ") has no value here");
        out.append(last, (*it)[0].first);
        out += value->second;
        last = (*it)[0].second;
    }
    out.append(last, text.cend());
    return out;
}

bool goby::apps::zeromq::MapAction::uses_route(const Config& cfg)
{
    for (const auto& publish : cfg.publish())
        if (publish.value().find("$(POINTS)") != std::string::npos)
            return true;
    return false;
}

goby::apps::zeromq::MapAction::MapAction(const Config& cfg, bool has_datum) : cfg_(cfg)
{
    const auto allowed = values_for(cfg_.where());
    const std::set<std::string> allowed_in_point{"LAT",   "LON",      "XPOS", "YPOS",
                                                 "INDEX", "PLATFORM", "TIME"};
    ActionValues examples;
    for (const auto& name : allowed) examples[name] = "0";
    examples["PLATFORM"] = "platform";
    examples["NAME"] = "vehicle";
    const std::vector<ActionValues> example_points(
        2, {{"LAT", "0"}, {"LON", "0"}, {"XPOS", "0"}, {"YPOS", "0"}});

    auto check =
        [&](const std::string& text, const std::set<std::string>& names, const std::string& place)
    {
        for (std::sregex_iterator it(text.begin(), text.end(), value_pattern()), end; it != end;
             ++it)
        {
            const auto name = (*it)[1].str();
            if (!names.count(name))
                throw std::runtime_error("action \"" + cfg_.label() + "\" uses $(" + name +
                                         "), which " + place + " does not have");
            if ((name == "XPOS" || name == "YPOS") && !has_datum)
                throw std::runtime_error("action \"" + cfg_.label() + "\" uses $(" + name +
                                         "), which needs app.geodesy");
        }
    };
    for (const auto& publish : cfg_.publish())
    {
        check(publish.value(), allowed, "a " + Config::Where_Name(cfg_.where()) + " action");
        check(publish.point(), allowed_in_point, "a route point");
        if (publish.value().find("$(POINTS)") != std::string::npos && !publish.has_point())
            throw std::runtime_error("action \"" + cfg_.label() +
                                     "\" uses $(POINTS) but has no point to write each with");
    }
    if (cfg_.publish_size() == 0)
        throw std::runtime_error("action \"" + cfg_.label() + "\" publishes nothing");

    try
    {
        fill(examples, example_points);
    }
    catch (const std::exception& e)
    {
        throw std::runtime_error("action \"" + cfg_.label() + "\": " + e.what());
    }
}

std::vector<goby::apps::zeromq::MapAction::Publication>
goby::apps::zeromq::MapAction::fill(const ActionValues& values,
                                    const std::vector<ActionValues>& points) const
{
    std::vector<Publication> publications;
    for (const auto& publish : cfg_.publish())
    {
        auto publish_values = values;
        if (publish.has_point())
        {
            std::string route;
            for (std::size_t i = 0; i < points.size(); ++i)
            {
                auto point_values = values;
                for (const auto& [name, value] : points[i]) point_values[name] = value;
                point_values["INDEX"] = std::to_string(i + 1);
                route += (i ? publish.point_separator() : "") +
                         substitute(publish.point(), point_values);
            }
            publish_values["POINTS"] = route;
        }

        if (!dccl::DynamicProtobufManager::find_descriptor(publish.type()))
            throw std::runtime_error("type " + publish.type() +
                                     " is not loaded (load_shared_library or load_proto_file)");
        auto message = dccl::DynamicProtobufManager::new_protobuf_message<
            std::shared_ptr<google::protobuf::Message>>(publish.type());

        google::protobuf::TextFormat::Parser parser;
        ParseErrors errors;
        parser.RecordErrorsTo(&errors);
        if (!parser.ParseFromString(substitute(publish.value(), publish_values), message.get()))
            throw std::runtime_error(publish.type() + " " + errors.text);
        publications.push_back({publish.group(), message});
    }
    return publications;
}

void goby::apps::zeromq::MapOutbox::post(Request request)
{
    std::lock_guard<std::mutex> lock(mutex_);
    requests_.push_back(std::move(request));
}

std::vector<goby::apps::zeromq::MapOutbox::Request> goby::apps::zeromq::MapOutbox::take()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Request> requests(requests_.begin(), requests_.end());
    requests_.clear();
    return requests;
}

void goby::apps::zeromq::MapOutbox::disable(int action)
{
    std::lock_guard<std::mutex> lock(mutex_);
    disabled_.insert(action);
}

std::set<int> goby::apps::zeromq::MapOutbox::disabled() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return disabled_;
}
