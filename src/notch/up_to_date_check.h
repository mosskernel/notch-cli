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
    const Project *project;                   // the Target's own Project, one of the projects of the UpToDateCheck; not null
    const Target *target;                     // the one in project->targets, which begin and finish get; not null, has Steps
    std::span<const std::string> args;        // Target arguments; empty for a Target that doesn't get them
    std::vector<QualifiedName> dependencies;  // what ownDependencies in runner.h gives for it
};

// The TargetCheck of a real run. Make one for the whole run, so that it knows the
// Fingerprints of Dependencies that ran earlier.
class UpToDateCheck : public TargetCheck {
public:
    // projects are those of the run, which outlive this object. Every Project that the
    // inputs of targets reach is in it, and their Shared Inputs form no cycle, as for
    // findInputFiles.
    //
    // targets holds every Target with Steps in the Run order, each once, in any order, and
    // may be empty. With force, no Target is up to date, but Fingerprints are still
    // stored. shell is the kind of Shell that runs the Steps. The up-to-date lines and
    // the warnings of step_report.h go to log, which must outlive this object. Reads and
    // changes nothing on disk yet.
    UpToDateCheck(std::span<const Project> projects, std::vector<CheckedTarget> targets, bool force, ShellKind shell, std::ostream &log);

    UpToDateCheck(const UpToDateCheck &) = delete;
    UpToDateCheck &operator=(const UpToDateCheck &) = delete;

    ~UpToDateCheck() override;

    // Works out the Fingerprint of target, which must be in targets. It has none when it
    // has no inputs, or when one of its dependencies has none in this run: because that
    // one has none itself, failed, hasn't had its turn, or lost it as below. Its Inputs
    // aren't looked at then. It has none either when fingerprintOf says so, which writes the
    // warning for what is unreadable, or one for each unmatched entry, in their order:
    // - for an entry of the Target's own list, writeUnmatchedInput, for every Target that has
    //   one;
    // - for an entry of Shared Inputs, writeUnmatchedSharedInput, at most once for each
    //   Project and entry in the life of this object. Another Target that reaches the entry
    //   and for which it is unmatched has no Fingerprint either, without a line.
    //
    // Returns kUpToDate, after the up-to-date line, when target has a Fingerprint,
    // isUpToDate holds for it and there is no force. Changes nothing on disk then.
    //
    // Otherwise returns kRun, after removing the stored Fingerprint of target, and when
    // it has outputs also those of all other Targets of its Project with an overlapping
    // Output, whether or not they are in targets. Outputs overlap when isSameOrInside
    // holds for what resolveEntry gives for them, in one order or the other.
    //
    // Those others then have no Fingerprint any more in this run for what depends on them,
    // also when they were up to date. Nor has a Target that depends on one, directly or
    // through others, and that has begun or ended by now. One that has ended keeps what
    // is stored for it. target itself keeps its Fingerprint, also when it depends on one.
    //
    // A Fingerprint that can't be removed gives its warning, here and in finish, at
    // most once for each path in the life of this object. It changes nothing else.
    TargetTurn begin(const Target &target) override;

    // Removes the stored Fingerprints of the other Targets with an overlapping Output
    // again. Then, when target succeeded and has a Fingerprint, stores the one that begin
    // worked out, not that of what is on disk now. When it can't be stored, that gives the
    // warning, but target still has its Fingerprint in this run. While a Target with an
    // overlapping Output is between begin and finish, it is stored too, but what depends
    // on target doesn't get it. When target didn't succeed or lost its Fingerprint since
    // begin, nothing is stored and it has none any more, so that what depends on it
    // doesn't have one either.
    void finish(const Target &target, bool succeeded) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace notch

#endif  // NOTCH_UP_TO_DATE_CHECK_H_
