// Copyright 2026:
//   GobySoft, LLC (2013-)
//   Community contributors (see AUTHORS file)
// File authors:
//   Toby Schneider <toby@gobysoft.org>
//
//
// This file is part of the Goby Underwater Autonomy Project Libraries
// ("The Goby Libraries").
//
// The Goby Libraries are free software: you can redistribute them and/or modify
// them under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 2.1 of the License, or
// (at your option) any later version.
//
// The Goby Libraries are distributed in the hope that they will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with Goby.  If not, see <http://www.gnu.org/licenses/>.

#ifndef GOBY_MIDDLEWARE_LOG_TIME_SHIFT_H
#define GOBY_MIDDLEWARE_LOG_TIME_SHIFT_H

#include <chrono>

#include <google/protobuf/message.h>

#include "goby/middleware/log/cf_metadata.h"

namespace goby
{
namespace middleware
{
namespace log
{
/// \brief Moves the times within Protobuf messages by a fixed offset, e.g. to play back a log as if it were recorded now.
///
/// A field is moved if it is a time since the Unix epoch as cf::Resolver finds it: a numeric field with a unit of time and the CF standard name "time", or the time_field of its message. Durations (a unit of time without the standard name) are left alone, as are fields that are not set or are zero.
class TimeShifter
{
  public:
    TimeShifter() = default;
    explicit TimeShifter(cf::Resolver resolver) : resolver_(std::move(resolver)) {}

    /// \return The number of values changed
    int shift(google::protobuf::Message* msg, std::chrono::microseconds offset);

  private:
    using Path = std::vector<const google::protobuf::FieldDescriptor*>;

    int shift(google::protobuf::Message* msg, const google::protobuf::Descriptor* root, Path& path,
              std::chrono::microseconds offset);

  private:
    cf::Resolver resolver_;
};

} // namespace log
} // namespace middleware
} // namespace goby

#endif
