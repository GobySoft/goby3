// Copyright 2009-2026:
//   GobySoft, LLC (2013-)
//   Massachusetts Institute of Technology (2007-2014)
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

#ifndef GOBY_MIDDLEWARE_MAP_GROUPS_H
#define GOBY_MIDDLEWARE_MAP_GROUPS_H

#include "goby/middleware/group.h"

namespace goby
{
namespace middleware
{
namespace map
{
namespace groups
{
/// goby.middleware.protobuf.map.Feature: geometry for maps such as goby_liaison's Map tab
constexpr goby::middleware::Group feature{"goby::middleware::map::feature"};
} // namespace groups
} // namespace map
} // namespace middleware
} // namespace goby

#endif
