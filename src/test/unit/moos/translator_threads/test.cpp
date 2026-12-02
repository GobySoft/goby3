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

// Builds goby::moos::MOOSTranslators on several threads at once, as goby_moos_gateway does when
// two plugins each launch a translator thread that holds one. Every MOOSTranslator constructor
// registers its algorithms with the process-wide DCCLAlgorithmPerformer, so these threads create
// the singleton and insert into its maps at the same moment. The test checks that every thread
// got the same performer and that the algorithms it holds still work; a ThreadSanitizer build
// (SANITIZE_THREAD) also reports any unsynchronised access to the singleton or its maps.

#include <atomic>   // for atomic
#include <cassert>  // for assert
#include <iostream> // for cout
#include <set>      // for set
#include <thread>   // for thread
#include <vector>   // for vector

#include "goby/moos/moos_translator.h"
#include "goby/moos/transitional/message_algorithms.h"
#include "goby/moos/transitional/message_val.h"

int main()
{
    using goby::moos::transitional::DCCLAlgorithmPerformer;
    constexpr int num_threads = 8;

    std::atomic<int> ready{0};
    std::vector<DCCLAlgorithmPerformer*> performers(num_threads, nullptr);
    std::vector<std::thread> threads;
    for (int i = 0; i < num_threads; ++i)
    {
        threads.emplace_back(
            [&, i]()
            {
                // start every constructor together, to make the overlap as likely as possible
                ++ready;
                while (ready < num_threads) std::this_thread::yield();
                goby::moos::MOOSTranslator translator;
                performers[i] = DCCLAlgorithmPerformer::getInstance();
            });
    }
    for (auto& t : threads) t.join();

    std::set<DCCLAlgorithmPerformer*> distinct(performers.begin(), performers.end());
    assert(distinct.size() == 1);
    assert(*distinct.begin() == DCCLAlgorithmPerformer::getInstance());

    goby::moos::transitional::DCCLMessageVal val(std::string("abc"));
    DCCLAlgorithmPerformer::getInstance()->run_algorithm("to_upper", val, {});
    std::string upper = val;
    assert(upper == "ABC");

    std::cout << "all tests passed" << std::endl;
    return 0;
}
