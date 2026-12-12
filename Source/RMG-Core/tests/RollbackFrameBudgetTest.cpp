// From the repo root: c++ -std=c++17 -ISource Source/RMG-Core/tests/RollbackFrameBudgetTest.cpp -o /tmp/frame-budget && /tmp/frame-budget
#include <RMG-Core/RollbackFrameBudget.hpp>
#include <cassert>

using namespace std::chrono_literals;

int main()
{
    rmgk::timing::RollbackFrameBudget budget;
    for (int frame = 0; frame < 16; ++frame)
    {
        assert(!budget.ready());
        budget.record(100us, 4ms, 0);
    }
    assert(budget.ready());
    assert(budget.padReserve(0) == 6100us);
    assert(budget.remoteReserve() == 5ms);

    // An 8 ms lead at 60 Hz leaves about 8.67 ms before the early present.
    // A 2 ms wait fits at first. A slow sample/save on a different depth
    // must also be budgeted on the next clean frame. The remote wait
    // starts after that work and keeps its original estimate.
    assert(2ms + budget.padReserve(0) < 8667us);
    budget.record(3ms, 4ms, 1);
    assert(budget.padReserve(0) == 9ms);
    assert(2ms + budget.padReserve(0) > 8667us);
    assert(budget.remoteReserve() == 5ms);
    assert(budget.padReserve(3) == 8ms); // fallback also includes input costs

    for (int i = 0; i < 15; ++i)
        budget.record(100us, 4ms, 0);
    assert(budget.padReserve(0) == 9ms);
    budget.record(100us, 4ms, 0);
    assert(budget.padReserve(0) == 6100us);

    // A new session must forget old depth samples as well as read costs.
    budget = {};
    assert(!budget.ready());
    for (int i = 0; i < 16; ++i)
        budget.record(200us, 100us, 2);
    assert(budget.padReserve(0) == 2700us); // use a deeper bucket and the minimum margin
    assert(budget.remoteReserve() == 4ms);
    for (int i = 0; i < 3; ++i)
        budget.record(200us, 8ms, 8);
    assert(budget.padReserve(7) == 9200us); // fewer than four samples
    budget.record(200us, 8ms, 10);
    assert(budget.padReserve(7) == 10200us);
    assert(budget.padReserve(10) == 10200us);
    assert(budget.remoteReserve() == 9ms);
}
