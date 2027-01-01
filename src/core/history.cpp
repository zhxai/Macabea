#include "core/history.h"

#include <algorithm>

namespace macabea::core {

Transaction Transaction::single(EditOp op, size_t before, size_t after, uint64_t group) {
    Transaction t;
    t.ops.push_back(std::move(op));
    t.caret_before = before;
    t.caret_after = after;
    t.group = group;
    return t;
}

History::History(size_t cap) : cap_(cap < 1 ? 1 : cap) {}

void History::clear() {
    undo_.clear();
    redo_.clear();
}

void History::push(Transaction txn, bool merge) {
    redo_.clear();
    if (merge && !undo_.empty() && undo_.back().group == txn.group) {
        auto& last = undo_.back();
        for (auto& op : txn.ops) last.ops.push_back(std::move(op));
        last.caret_after = txn.caret_after;
        return;
    }
    undo_.push_back(std::move(txn));
    if (undo_.size() > cap_) undo_.erase(undo_.begin());
}

template <typename Iter, typename TextOf, typename OldLen>
static std::pair<size_t, size_t> apply_ops(Iter begin, Iter end, TextBuffer& buf, TextOf text_of, OldLen old_len) {
    size_t start = (size_t)-1, finish = 0;
    for (Iter it = begin; it != end; ++it) {
        const EditOp& op = *it;
        size_t op_end = op.start + old_len(op);
        std::string text = text_of(op);
        buf.replace(op.start, op_end, text);
        start = std::min(start, op.start);
        finish = std::max(finish, op.start + text.size());
    }
    if (start == (size_t)-1) return {0, 0};
    return {start, finish};
}

std::optional<Jump> History::undo(TextBuffer& buf) {
    if (undo_.empty()) return std::nullopt;
    Transaction txn = std::move(undo_.back());
    undo_.pop_back();
    auto range = apply_ops(txn.ops.rbegin(), txn.ops.rend(), buf,
                           [](const EditOp& op) { return op.removed; },
                           [](const EditOp& op) { return op.inserted.size(); });
    size_t caret = txn.caret_before;
    redo_.push_back(std::move(txn));
    return Jump{caret, range.first, range.second};
}

std::optional<Jump> History::redo(TextBuffer& buf) {
    if (redo_.empty()) return std::nullopt;
    Transaction txn = std::move(redo_.back());
    redo_.pop_back();
    auto range = apply_ops(txn.ops.begin(), txn.ops.end(), buf,
                           [](const EditOp& op) { return op.inserted; },
                           [](const EditOp& op) { return op.removed.size(); });
    size_t caret = txn.caret_after;
    undo_.push_back(std::move(txn));
    return Jump{caret, range.first, range.second};
}

}  // namespace macabea::core
