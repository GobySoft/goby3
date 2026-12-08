// Copyright 2016-2026:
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

#ifndef GOBY_MIDDLEWARE_LOG_HDF5_HDF5_PROTOBUF_VALUES_H
#define GOBY_MIDDLEWARE_LOG_HDF5_HDF5_PROTOBUF_VALUES_H

#include "goby/middleware/log/hierarchical/protobuf_values.h"

namespace goby
{
namespace middleware
{
namespace hdf5
{
using log::hierarchical::PBMeta;
using log::hierarchical::retrieve_default_value;
using log::hierarchical::retrieve_empty_value;
using log::hierarchical::retrieve_repeated_value;
using log::hierarchical::retrieve_single_present_value;
using log::hierarchical::retrieve_single_value;
} // namespace hdf5
} // namespace middleware
} // namespace goby

#endif
