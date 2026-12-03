#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace OpenWifi::WifiCacheIndex {
    using Number = std::uint64_t;
    using Numbers = std::vector<Number>;
    struct Entry {
        Numbers SNs_;
        Numbers Reverse_SNs_;
    };
    using Snapshot = std::map<std::string, Entry>;

    // The public client cache returns 12-digit MAC addresses; reject malformed
    // rows instead of letting stoull abort a refresh or partially update an index.
    inline bool Parse(std::string_view text, Number &value) {
        if (text.size() != 12) return false;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 16);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size();
    }
    inline Number Reverse(Number value) {
        Number result = 0;
        for (unsigned i = 0; i < 12; ++i) {
            result = (result << 4) | (value & 15);
            value >>= 4;
        }
        return result;
    }
    inline void SortUnique(Numbers &values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    }
    inline void RebuildReverse(Entry &entry) {
        entry.Reverse_SNs_.clear();
        entry.Reverse_SNs_.reserve(entry.SNs_.size());
        for (auto number : entry.SNs_) entry.Reverse_SNs_.push_back(Reverse(number));
        std::sort(entry.Reverse_SNs_.begin(), entry.Reverse_SNs_.end());
    }
    inline void ReserveOne(Numbers &numbers) {
        if (numbers.size() == numbers.capacity()) {
            const auto size = numbers.size();
            // Reserve before modifying either index, with geometric growth.
            numbers.reserve(size && size <= numbers.max_size() / 2 ? size * 2 : size + 1);
        }
    }
    inline void Add(Entry &entry, Number number) {
        auto &normal = entry.SNs_;
        auto &reverse = entry.Reverse_SNs_;
        auto pos = std::lower_bound(normal.begin(), normal.end(), number);
        if (pos != normal.end() && *pos == number) return;
        const auto offset = pos - normal.begin();
        ReserveOne(normal);
        ReserveOne(reverse);
        normal.insert(normal.begin() + offset, number);
        const auto reversed = Reverse(number);
        reverse.insert(std::lower_bound(reverse.begin(), reverse.end(), reversed), reversed);
    }
    inline void Remove(Entry &entry, Number number) {
        auto &normal = entry.SNs_;
        auto pos = std::lower_bound(normal.begin(), normal.end(), number);
        if (pos == normal.end() || *pos != number) return;
        normal.erase(pos);
        auto &reverse = entry.Reverse_SNs_;
        const auto reversed = Reverse(number);
        auto rpos = std::lower_bound(reverse.begin(), reverse.end(), reversed);
        if (rpos != reverse.end() && *rpos == reversed) reverse.erase(rpos);
    }
    inline Snapshot Build(const std::vector<std::pair<std::string, std::string>> &rows,
                          std::size_t &invalid) {
        Snapshot result;
        invalid = 0;
        for (const auto &row : rows) {
            Number number = 0;
            if (!Parse(row.first, number)) { ++invalid; continue; }
            result[row.second].SNs_.push_back(number);
        }
        for (auto &[venue, entry] : result) {
            (void)venue;
            SortUnique(entry.SNs_);
            RebuildReverse(entry);
        }
        return result;
    }

    // All calls are serialized by WifiClientCache::Mutex_. Record the last
    // mutation per (venue, MAC) while the DB snapshot is being read/built.
    // A busy refresh that exceeds this bound is abandoned, never published
    // with missing changes. The currently serving index stays intact.
    class RefreshJournal {
      public:
        explicit RefreshJournal(std::size_t maxChanges = 65536) : max_(maxChanges) {}
        bool Begin() {
            if (active_) return false;
            changes_.clear();
            size_ = 0;
            overflow_ = false;
            active_ = true;
            return true;
        }
        void Record(const std::string &venue, Number number, bool present) noexcept {
            if (!active_ || overflow_) return;
            try {
                auto &byNumber = changes_[venue];
                auto it = byNumber.find(number);
                if (it != byNumber.end()) { it->second = present; return; }
                if (size_ >= max_) { overflow_ = true; return; }
                byNumber.emplace(number, present);
                ++size_;
            } catch (...) { overflow_ = true; }
        }
        bool Apply(Snapshot &next) const {
            if (!active_ || overflow_) return false;
            for (const auto &[venue, changes] : changes_) {
                auto &entry = next[venue];
                Numbers merged;
                merged.reserve(entry.SNs_.size() + changes.size());
                auto current = entry.SNs_.begin();
                for (const auto &[number, present] : changes) {
                    while (current != entry.SNs_.end() && *current < number)
                        merged.push_back(*current++);
                    if (current != entry.SNs_.end() && *current == number) ++current;
                    if (present) merged.push_back(number);
                }
                merged.insert(merged.end(), current, entry.SNs_.end());
                entry.SNs_.swap(merged);
                RebuildReverse(entry);
            }
            return true;
        }
        void End() noexcept {
            changes_.clear(); size_ = 0; active_ = false; overflow_ = false;
        }
      private:
        std::map<std::string, std::map<Number, bool>> changes_;
        std::size_t max_, size_ = 0;
        bool active_ = false, overflow_ = false;
    };
} // namespace OpenWifi::WifiCacheIndex
