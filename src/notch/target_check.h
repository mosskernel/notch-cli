#ifndef NOTCH_TARGET_CHECK_H_
#define NOTCH_TARGET_CHECK_H_

// Internal to notch_core: what a run asks and tells about its Targets, both one after
// another and at the same time, so that one set of rules decides what is up to date.

#include "notch/project.h"

namespace notch {

// What a Target does when its turn comes.
enum class TargetTurn {
    kRun,       // its Steps run
    kUpToDate,  // they don't: it has succeeded already
};

// Decides whether a Target has to run, and hears how it ended. Used from one thread, for
// one run. A Target is identified by its address, and is the same object in begin and in
// finish. Several Targets can be between their begin and finish at once.
//
// begin and finish write their own lines to the log of the run, and flush it. The caller
// writes nothing for them, but has to look at the state of the log afterwards. They throw
// nothing but std::bad_alloc.
class TargetCheck {
public:
    virtual ~TargetCheck() = default;

    // To call when the turn of target comes: everything it depends on has succeeded,
    // and its first Step hasn't been echoed or started. At most once for each Target in
    // a run, and only for one with Steps. When it returns kUpToDate, it has written the
    // up-to-date line, target counts as succeeded, and finish isn't called for it.
    virtual TargetTurn begin(const Target &target) = 0;

    // To call exactly once for each begin that returned kRun, however target ends, also
    // when none of its Steps started. succeeded is true only when all its Steps ran, each
    // exited 0, and notch got no request to stop or end while they did, as far as the
    // caller knows. Call it before begin for any Target that depends on target.
    virtual void finish(const Target &target, bool succeeded) = 0;
};

}  // namespace notch

#endif  // NOTCH_TARGET_CHECK_H_
