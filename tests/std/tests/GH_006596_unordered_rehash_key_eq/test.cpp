// Copyright (c) Microsoft Corporation.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace std;

// GH-6596: <xhash>: An insertion that rehashes clears the container when key_eq throws during the rehash

struct Key {
    int id;
    int seq;
};

int g_eq_calls      = 0;
int g_throw_eq_at   = 0;
int g_hash_calls    = 0;
int g_throw_hash_at = 0;

struct CollidingHash {
    size_t operator()(const Key&) const noexcept {
        return 0;
    }
};

struct GroupedHash {
    size_t operator()(const Key& k) const noexcept {
        return static_cast<size_t>(k.id / 2);
    }
};

struct ThrowingHash {
    size_t operator()(const Key& k) const {
        if (g_throw_hash_at != 0 && ++g_hash_calls == g_throw_hash_at) {
            throw runtime_error("hash failed");
        }
        return static_cast<size_t>(k.id);
    }
};

struct ThrowingEq {
    bool operator()(const Key& a, const Key& b) const {
        if (g_throw_eq_at != 0 && ++g_eq_calls == g_throw_eq_at) {
            throw runtime_error("key_eq failed");
        }
        return a.id == b.id;
    }
};

int extract_id(const Key& k) {
    return k.id;
}

int extract_id(const pair<const Key, int>& p) {
    return p.first.id;
}

template <class Container>
void emplace_seed(Container& c, int id, true_type) {
    c.insert(Key{id, 0});
}

template <class Container>
void emplace_seed(Container& c, int id, false_type) {
    c.emplace(Key{id, 0}, id);
}

template <class Container>
void fill_to_rehash_boundary(Container& c, int& next_id) {
    do {
        emplace_seed(c, next_id++, is_same<typename Container::value_type, Key>{});
    } while (static_cast<float>(c.size() + 1) <= c.max_load_factor() * static_cast<float>(c.bucket_count()));
}

template <class Container, class Op>
void test_throwing_key_eq_on_rehash(Op insert_one) {
    for (int n = 1;; ++n) {
        Container c;
        int next_id   = 0;
        g_throw_eq_at = 0;
        fill_to_rehash_boundary(c, next_id);

        const size_t orig_size = c.size();
        vector<int> orig_ids;
        for (const auto& elem : c) {
            orig_ids.push_back(extract_id(elem));
        }
        sort(orig_ids.begin(), orig_ids.end());

        g_eq_calls    = 0;
        g_throw_eq_at = n;
        try {
            insert_one(c, next_id);
            g_throw_eq_at = 0;
            assert(c.size() == orig_size + 1);
            break;
        } catch (const runtime_error&) {
            g_throw_eq_at = 0;
            assert(c.size() == orig_size);

            vector<int> cur_ids;
            for (const auto& elem : c) {
                cur_ids.push_back(extract_id(elem));
            }
            sort(cur_ids.begin(), cur_ids.end());
            assert(cur_ids == orig_ids);
        }
    }
}

void test_rehash_does_not_call_key_eq_and_preserves_multi_groups() {
    g_throw_eq_at = 0;
    unordered_multiset<Key, GroupedHash, ThrowingEq> ms;
    for (int id = 0; id < 12; ++id) {
        ms.insert(Key{id, 1});
        ms.insert(Key{id, 2});
        ms.insert(Key{id, 3});
    }

    // Record exact relative order of equivalent elements before rehash.
    vector<vector<int>> expected_seqs(12);
    for (int id = 0; id < 12; ++id) {
        const auto range = ms.equal_range(Key{id, 0});
        for (auto it = range.first; it != range.second; ++it) {
            expected_seqs[static_cast<size_t>(id)].push_back(it->seq);
        }
        assert(expected_seqs[static_cast<size_t>(id)].size() == 3);
    }

    // Any key_eq call during rehash or reserve must throw.
    g_eq_calls    = 0;
    g_throw_eq_at = 1;
    ms.rehash(ms.bucket_count() * 4);
    ms.reserve(512);
    assert(g_eq_calls == 0);

    // Copy assignment also rehashes via _Reinsert_with_invalid_vec and must not call key_eq.
    unordered_multiset<Key, GroupedHash, ThrowingEq> ms_copy;
    ms_copy = ms;
    assert(g_eq_calls == 0);
    g_throw_eq_at = 0;

    const unordered_multiset<Key, GroupedHash, ThrowingEq>* const containers[] = {&ms, &ms_copy};
    for (const auto* const cont : containers) {
        assert(cont->size() == 36);
        for (int id = 0; id < 12; ++id) {
            const auto range = cont->equal_range(Key{id, 0});
            vector<int> actual_seqs;
            for (auto it = range.first; it != range.second; ++it) {
                assert(it->id == id);
                actual_seqs.push_back(it->seq);
            }
            assert(actual_seqs == expected_seqs[static_cast<size_t>(id)]);
        }
    }
}

void test_throwing_hash_during_rehash_leaves_valid_empty_container() {
    g_throw_eq_at   = 0;
    g_throw_hash_at = 0;
    unordered_set<Key, ThrowingHash, ThrowingEq> s;
    for (int i = 0; i < 8; ++i) {
        s.insert(Key{i, 0});
    }

    g_hash_calls    = 0;
    g_throw_hash_at = 4;
    bool threw      = false;
    try {
        s.rehash(64);
    } catch (const runtime_error&) {
        threw = true;
    }
    g_throw_hash_at = 0;
    assert(threw);
    assert(s.empty());

    // Container must remain usable after a throwing hash during rehash.
    s.insert(Key{42, 0});
    assert(s.size() == 1);
    assert(s.count(Key{42, 0}) == 1);
}

int main() {
    using USet      = unordered_set<Key, CollidingHash, ThrowingEq>;
    using UMap      = unordered_map<Key, int, CollidingHash, ThrowingEq>;
    using UMultiSet = unordered_multiset<Key, CollidingHash, ThrowingEq>;
    using UMultiMap = unordered_multimap<Key, int, CollidingHash, ThrowingEq>;

    test_throwing_key_eq_on_rehash<USet>([](USet& c, int id) { c.insert(Key{id, 0}); });
    test_throwing_key_eq_on_rehash<USet>([](USet& c, int id) { c.emplace(Key{id, 0}); });
    test_throwing_key_eq_on_rehash<USet>([](USet& c, int id) { c.emplace_hint(c.cbegin(), Key{id, 0}); });

    test_throwing_key_eq_on_rehash<UMap>([](UMap& c, int id) { c.insert({Key{id, 0}, id}); });
    test_throwing_key_eq_on_rehash<UMap>([](UMap& c, int id) { c.emplace(Key{id, 0}, id); });
    test_throwing_key_eq_on_rehash<UMap>([](UMap& c, int id) { c.emplace_hint(c.cbegin(), Key{id, 0}, id); });

    test_throwing_key_eq_on_rehash<UMultiSet>([](UMultiSet& c, int id) { c.insert(Key{id, 0}); });
    test_throwing_key_eq_on_rehash<UMultiSet>([](UMultiSet& c, int id) { c.emplace(Key{id, 0}); });
    test_throwing_key_eq_on_rehash<UMultiSet>([](UMultiSet& c, int id) { c.emplace_hint(c.cbegin(), Key{id, 0}); });

    test_throwing_key_eq_on_rehash<UMultiMap>([](UMultiMap& c, int id) { c.insert({Key{id, 0}, id}); });
    test_throwing_key_eq_on_rehash<UMultiMap>([](UMultiMap& c, int id) { c.emplace(Key{id, 0}, id); });
    test_throwing_key_eq_on_rehash<UMultiMap>([](UMultiMap& c, int id) { c.emplace_hint(c.cbegin(), Key{id, 0}, id); });

    test_rehash_does_not_call_key_eq_and_preserves_multi_groups();
    test_throwing_hash_during_rehash_leaves_valid_empty_container();
}
