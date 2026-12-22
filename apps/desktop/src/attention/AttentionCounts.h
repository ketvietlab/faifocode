// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace faifocode::attention {

enum class Group { NeedsReply, NeedsReview, Results };

// Conversations waiting for the user, by what they have to do. A conversation counts once, in
// the group of its most urgent fact.
struct Counts final {
    int needsReply{0};
    int needsReview{0};
    int results{0};

    [[nodiscard]] int total() const { return needsReply + needsReview + results; }
    void add(Group group) {
        ++(group == Group::NeedsReply    ? needsReply
           : group == Group::NeedsReview ? needsReview
                                         : results);
    }

    friend bool operator==(const Counts&, const Counts&) = default;
};

} // namespace faifocode::attention
