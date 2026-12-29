#ifndef NOTCH_UP_TO_DATE_CHECK_H_
#define NOTCH_UP_TO_DATE_CHECK_H_

// Internal to notch_core: the rules of spec 0013 for which Targets of a run are up to
// date, and for when their Fingerprints are stored and removed.

#include <memory>
#include <ostream>
#include <span>
#include <string>
#include <vector>

#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/target_check.h"

namespace notch {

// A Target of a run, with what its Fingerprint needs. Everything pointed to outlives the
// UpToDateCheck.
struct CheckedTarget {
    QualifiedName name;
    std::string shown_name;                   // how every line names it: plain or qualified
    const Project *project;                   // the Target's own Project; not null
    const Target *target;                     // the one in project->targets, which begin and finish get; not null, has Steps
    std::span<const std::string> args;        // Target arguments; empty for a Target that doesn't get them
    std::vector<QualifiedName> dependencies;  // what ownDependencies in runner.h gives for it
};

// The TargetCheck of a real run. Make one for the whole run, so that it knows the
// Fingerprints of Dependencies that ran earlier.
class UpToDateCheck : public TargetCheck {
public:
    // targets holds every Target with Steps in the Run order, each once, in any order, and
    // may be empty. With force, no Target is up to date, but Fingerprints are still
    // stored. shell is the kind of Shell that runs the Steps. The up-to-date lines and
    // the warnings of step_report.h go to log, which must outlive this object. Reads and
    // changes nothing on disk yet.
    UpToDateCheck(std::vector<CheckedTarget> targets, bool force, ShellKind shell, std::ostream &log);

    UpToDateCheck(const UpToDateCheck &) = delete;
    UpToDateCheck &operator=(const UpToDateCheck &) = delete;

    ~UpToDateCheck() override;

    // Works out the Fingerprint of target, which must be in targets. It has none when it
    // has no inputs, or when one of its dependencies has none in this run: because that
    // one has none itself, failed, or hasn't had its turn. Its Inputs aren't looked at
    // then. It has none either when fingerprintOf says so, which writes a warning for
    // each unmatched entry, or the one for what is unreadable.
    //
    // Returns kUpToDate, after the up-to-date line, when target has a Fingerprint,
    // isUpToDate holds for it and there is no force. Changes nothing on disk then.
    //
    // Otherwise returns kRun, after removing the stored Fingerprint of target, and when
    // it has outputs also those of all other Targets of its Project with an overlapping
    // Output, whether or not they are in targets. Outputs overlap when isSameOrInside
    // holds for what resolveEntry gives for them, in one order or the other.
    //
    // A Fingerprint that can't be removed gives its warning, here and in finish, at
    // most once for each path in the life of this object. It changes nothing else.
    TargetTurn begin(const Target &target) override;

    // Removes the stored Fingerprints of the other Targets with an overlapping Output
    // again. Then, when target succeeded and has a Fingerprint, stores the one that begin
    // worked out, not that of what is on disk now. When it can't be stored, that gives the
    // warning, but target still has its Fingerprint in this run. When target didn't
    // succeed, nothing is stored and it has no Fingerprint any more, so that what depends
    // on it doesn't have one either.
    void finish(const Target &target, bool succeeded) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace notch

#endif  // NOTCH_UP_TO_DATE_CHECK_H_
