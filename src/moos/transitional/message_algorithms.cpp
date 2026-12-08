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

#include <algorithm> // for max
#include <memory>    // for shared_ptr, __s...
#include <mutex>     // for mutex, lock_guard

#include <boost/algorithm/string/classification.hpp> // for is_any_ofF, is_...
#include <boost/algorithm/string/erase.hpp>          // for erase_all_copy
#include <boost/algorithm/string/split.hpp>          // for split

#include "goby/acomms/dccl/dccl.h" // for DCCLException

#include "message.h" // for DCCLMessage
#include "message_algorithms.h"
#include "message_val.h" // for DCCLMessageVal
#include "message_var.h" // for DCCLMessageVar

goby::moos::transitional::DCCLAlgorithmPerformer*
    goby::moos::transitional::DCCLAlgorithmPerformer::inst_ = nullptr;

namespace
{
// every MOOSTranslator adds its algorithms, and translators may be built on several threads;
// here rather than a member so that the class layout is unchanged
std::mutex algorithms_mutex;
} // namespace

// singleton class, use this to get pointer
goby::moos::transitional::DCCLAlgorithmPerformer*
goby::moos::transitional::DCCLAlgorithmPerformer::getInstance()
{
    std::lock_guard<std::mutex> lock(algorithms_mutex);
    if (!inst_)
        inst_ = new DCCLAlgorithmPerformer();

    return (inst_);
}

void goby::moos::transitional::DCCLAlgorithmPerformer::deleteInstance()
{
    std::lock_guard<std::mutex> lock(algorithms_mutex);
    delete inst_;
    inst_ = nullptr;
}

void goby::moos::transitional::DCCLAlgorithmPerformer::add_algorithm(const std::string& name,
                                                                     AlgFunction1 func)
{
    std::lock_guard<std::mutex> lock(algorithms_mutex);
    adv_map1_[name] = std::move(func);
}

void goby::moos::transitional::DCCLAlgorithmPerformer::add_adv_algorithm(const std::string& name,
                                                                         AlgFunction2 func)
{
    std::lock_guard<std::mutex> lock(algorithms_mutex);
    adv_map2_[name] = std::move(func);
}

void goby::moos::transitional::DCCLAlgorithmPerformer::algorithm(
    DCCLMessageVal& in, unsigned array_index, const std::string& algorithm,
    const std::map<std::string, std::vector<DCCLMessageVal> >& vals)
{
    if (in.empty())
        return;

    // algo_name:ref_variable_name1:ref_variable_name2...

    std::vector<std::string> ref_vars;
    std::string algorithm_deblanked = boost::erase_all_copy(algorithm, " ");
    boost::split(ref_vars, algorithm_deblanked, boost::is_any_of(":"));

    std::string alg;
    std::vector<DCCLMessageVal> tied_vals;

    for (std::vector<std::string>::size_type i = 1, n = ref_vars.size(); i < n; ++i)
    {
        auto it = vals.find(ref_vars[i]);
        if (it != vals.end())
        {
            if (array_index < it->second.size())
                tied_vals.push_back(it->second[array_index]);
            else
                tied_vals.push_back(it->second[0]);
        }
    }

    if (ref_vars.size() > 0)
        alg = ref_vars[0];

    run_algorithm(alg, in, tied_vals);
}

void goby::moos::transitional::DCCLAlgorithmPerformer::run_algorithm(
    const std::string& algorithm, DCCLMessageVal& in, const std::vector<DCCLMessageVal>& ref)
{
    // copied so that the algorithm runs without the lock held
    AlgFunction1 func1;
    AlgFunction2 func2;
    {
        std::lock_guard<std::mutex> lock(algorithms_mutex);
        // short form for simple algorithms
        if (adv_map1_.count(algorithm))
            func1 = adv_map1_.find(algorithm)->second;
        // longer form for more demanding algorithms
        else if (adv_map2_.count(algorithm))
            func2 = adv_map2_.find(algorithm)->second;
    }

    if (func1)
        func1(in);
    else if (func2)
        func2(in, ref);
}

// check validity of algorithm name and references
void goby::moos::transitional::DCCLAlgorithmPerformer::check_algorithm(const std::string& alg,
                                                                       const DCCLMessage& msg)
{
    if (alg.empty())
        return;

    std::vector<std::string> ref_vars;
    std::string algorithm_deblanked = boost::erase_all_copy(alg, " ");
    boost::split(ref_vars, algorithm_deblanked, boost::is_any_of(":"));

    // check if the algorithm exists
    // but ignore if no algorithms loaded (to use for testing tools)
    bool unknown;
    {
        std::lock_guard<std::mutex> lock(algorithms_mutex);
        unknown = (adv_map1_.size() || adv_map2_.size()) && !adv_map1_.count(ref_vars.at(0)) &&
                  !adv_map2_.count(ref_vars.at(0));
    }
    if (unknown)
        throw(goby::acomms::DCCLException("unknown algorithm defined: " + ref_vars.at(0)));

    for (std::vector<std::string>::size_type i = 1, n = ref_vars.size(); i < n; ++i)
    {
        bool ref_found = false;
        for (const std::shared_ptr<DCCLMessageVar>& mv : msg.header_const())
        {
            if (ref_vars[i] == mv->name())
            {
                ref_found = true;
                break;
            }
        }

        for (const std::shared_ptr<DCCLMessageVar>& mv : msg.layout_const())
        {
            if (ref_vars[i] == mv->name())
            {
                ref_found = true;
                break;
            }
        }

        if (!ref_found)
            throw(goby::acomms::DCCLException(
                std::string("no such reference message variable " + ref_vars.at(i) +
                            " used in algorithm: " + ref_vars.at(0))));
    }
}
