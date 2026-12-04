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

#include <cmath>

#include "time_shift.h"

namespace
{
using google::protobuf::FieldDescriptor;

// 0 marks a time that was never set
template <typename T> bool shifted(T value, double offset, T* result)
{
    if (value == 0)
        return false;
    *result = std::is_floating_point<T>::value ? static_cast<T>(value + offset)
                                               : static_cast<T>(value + std::llround(offset));
    return true;
}

// offset is in the units of the field
int shift_field(google::protobuf::Message* msg, const FieldDescriptor* field, double offset)
{
    const auto* refl = msg->GetReflection();
    int changed = 0;

#define GOBY_SHIFT_TIME_FIELD(CPPTYPE, TYPE, NAME)                                    \
    case FieldDescriptor::CPPTYPE:                                                    \
    {                                                                                 \
        TYPE value;                                                                   \
        if (field->is_repeated())                                                     \
        {                                                                             \
            for (int i = 0, n = refl->FieldSize(*msg, field); i < n; ++i)             \
            {                                                                         \
                if (shifted(refl->GetRepeated##NAME(*msg, field, i), offset, &value)) \
                {                                                                     \
                    refl->SetRepeated##NAME(msg, field, i, value);                    \
                    ++changed;                                                        \
                }                                                                     \
            }                                                                         \
        }                                                                             \
        else if (shifted(refl->Get##NAME(*msg, field), offset, &value))               \
        {                                                                             \
            refl->Set##NAME(msg, field, value);                                       \
            ++changed;                                                                \
        }                                                                             \
        break;                                                                        \
    }

    switch (field->cpp_type())
    {
        GOBY_SHIFT_TIME_FIELD(CPPTYPE_INT32, std::int32_t, Int32)
        GOBY_SHIFT_TIME_FIELD(CPPTYPE_INT64, std::int64_t, Int64)
        GOBY_SHIFT_TIME_FIELD(CPPTYPE_UINT32, std::uint32_t, UInt32)
        GOBY_SHIFT_TIME_FIELD(CPPTYPE_UINT64, std::uint64_t, UInt64)
        GOBY_SHIFT_TIME_FIELD(CPPTYPE_DOUBLE, double, Double)
        GOBY_SHIFT_TIME_FIELD(CPPTYPE_FLOAT, float, Float)
        default: break;
    }
#undef GOBY_SHIFT_TIME_FIELD

    return changed;
}
} // namespace

int goby::middleware::log::TimeShifter::shift(google::protobuf::Message* msg,
                                              std::chrono::microseconds offset)
{
    Path path;
    return shift(msg, msg->GetDescriptor(), path, offset);
}

int goby::middleware::log::TimeShifter::shift(google::protobuf::Message* msg,
                                              const google::protobuf::Descriptor* root, Path& path,
                                              std::chrono::microseconds offset)
{
    const auto* refl = msg->GetReflection();
    std::vector<const FieldDescriptor*> fields;
    refl->ListFields(*msg, &fields);

    int changed = 0;
    for (const auto* field : fields)
    {
        path.push_back(field);
        if (field->cpp_type() == FieldDescriptor::CPPTYPE_MESSAGE)
        {
            if (field->is_repeated())
            {
                for (int i = 0, n = refl->FieldSize(*msg, field); i < n; ++i)
                    changed +=
                        shift(refl->MutableRepeatedMessage(msg, field, i), root, path, offset);
            }
            else
            {
                changed += shift(refl->MutableMessage(msg, field), root, path, offset);
            }
        }
        else
        {
            const auto& variable = resolver_.variable(root, path);
            if (variable.epoch_time)
            {
                const auto unit = variable.units.substr(0, variable.units.find(" since "));
                changed +=
                    shift_field(msg, field, offset.count() / (cf::time_unit_seconds(unit) * 1e6));
            }
        }
        path.pop_back();
    }
    return changed;
}
