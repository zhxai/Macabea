// Undo / redo built from recorded edit operations.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/buffer.h"

namespace macabea::core {

struct Transaction {
    std::vector<EditOp> ops;
    size_t caret_before = 0;
    size_t caret_after = 0;
    uint64_t group = 0;
    static Transaction single(EditOp op, size_t before, size_t after, uint64_t group);
};

struct Jump {
    size_t caret = 0;
    size_t start = 0;
    size_t end = 0;
};

class History {
public:
    explicit History(size_t cap = 500);
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    size_t len() const { return undo_.size(); }
    void clear();
    void push(Transaction txn, bool merge);
    std::optional<Jump> undo(TextBuffer& buf);
    std::optional<Jump> redo(TextBuffer& buf);

private:
    std::vector<Transaction> undo_, redo_;
    size_t cap_;
};

}  // namespace macabea::core
