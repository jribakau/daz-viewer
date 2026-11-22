#pragma once

#include <compare>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace fv::scene {

/// A vector its copies share until one of them is changed (copy on write): what a model's versions
/// share whole when an edit leaves it alone (its parts, a vertex set's skin weights). Reading never
/// copies; a non-const access (operator[], begin(), push_back, ...) of one shared with another copy
/// copies it first, so the others stay as they were. Copies may be read on any thread; one is changed
/// only by its owner.
template <class T>
class SharedVector {
public:
  using value_type     = T;
  using size_type      = size_t;
  using iterator       = typename std::vector<T>::iterator;
  using const_iterator = typename std::vector<T>::const_iterator;

  SharedVector() = default;
  SharedVector(std::vector<T> items)  // NOLINT: a vector is one, as it is
      : m_items(std::make_shared<std::vector<T>>(std::move(items))) {}
  SharedVector(std::initializer_list<T> items)
      : SharedVector(std::vector<T>(items)) {}
  SharedVector(size_t count, const T& value)
      : SharedVector(std::vector<T>(count, value)) {}
  SharedVector& operator=(std::initializer_list<T> items) {
    m_items = std::make_shared<std::vector<T>>(items);
    return *this;
  }

  /// Its items, read
  const std::vector<T>& items() const { return m_items ? *m_items : none(); }
                        operator const std::vector<T>&() const { return items(); }  // NOLINT: read where a vector is
  size_t                size() const { return items().size(); }
  bool                  empty() const { return items().empty(); }
  const T&              operator[](size_t i) const { return items()[i]; }
  const T&              front() const { return items().front(); }
  const T&              back() const { return items().back(); }
  const T*              data() const { return items().data(); }
  const_iterator        begin() const { return items().begin(); }
  const_iterator        end() const { return items().end(); }
  const_iterator        cbegin() const { return items().begin(); }
  const_iterator        cend() const { return items().end(); }
  /// Whether `other` holds these very items: neither has been changed since one was copied from the other
  bool shares(const SharedVector& other) const { return m_items == other.m_items; }
  /// Its items themselves, the same object in every copy that hasn't changed them (what a cache keys on,
  /// weakly, so a copy freed since is never taken for another made where it was); none while empty
  std::shared_ptr<const std::vector<T>> shared() const { return m_items; }
  /// Whether `a` and `b` hold the same items: the same object (shares), else compared item by item
  friend bool operator==(const SharedVector& a, const SharedVector& b) { return a.shares(b) || a.items() == b.items(); }
  /// Whether `a` holds `b`'s items, compared item by item
  friend bool operator==(const SharedVector& a, const std::vector<T>& b) { return a.items() == b; }

  /// Its items, to change: its own copy first, when another shares them
  std::vector<T>& edit() {
    if(!m_items)
      m_items = std::make_shared<std::vector<T>>();
    else if(m_items.use_count() > 1)
      m_items = std::make_shared<std::vector<T>>(*m_items);
    return *m_items;
  }
  T&       operator[](size_t i) { return edit()[i]; }
  T&       front() { return edit().front(); }
  T&       back() { return edit().back(); }
  iterator begin() { return edit().begin(); }
  iterator end() { return edit().end(); }
  void     push_back(const T& item) { edit().push_back(item); }
  void     push_back(T&& item) { edit().push_back(std::move(item)); }
  template <class... Args>
  T& emplace_back(Args&&... args) {
    return edit().emplace_back(std::forward<Args>(args)...);
  }
  void pop_back() { edit().pop_back(); }
  void reserve(size_t count) { edit().reserve(count); }
  void resize(size_t count) { edit().resize(count); }
  void resize(size_t count, const T& value) { edit().resize(count, value); }
  void assign(size_t count, const T& value) { m_items = std::make_shared<std::vector<T>>(count, value); }
  template <class It>
  void assign(It first, It last) {
    m_items = std::make_shared<std::vector<T>>(first, last);
  }
  void clear() { m_items.reset(); }

private:
  static const std::vector<T>& none() {
    static const std::vector<T> empty;
    return empty;
  }

  std::shared_ptr<std::vector<T>> m_items;  // none while empty
};

/// A random-access iterator over items held by pointer (SharedItems'), giving the items themselves
template <class Place, class Ref>
class ItemIterator {
public:
  using iterator_category = std::random_access_iterator_tag;
  using iterator_concept  = std::random_access_iterator_tag;
  using value_type        = std::remove_cvref_t<Ref>;
  using difference_type   = std::ptrdiff_t;
  using reference         = Ref;
  using pointer           = std::remove_reference_t<Ref>*;

  ItemIterator() = default;
  explicit ItemIterator(Place at)
      : m_at(at) {}

  Ref           operator*() const { return **m_at; }
  pointer       operator->() const { return &**m_at; }
  Ref           operator[](difference_type n) const { return *m_at[n]; }
  ItemIterator& operator++() {
    ++m_at;
    return *this;
  }
  ItemIterator  operator++(int) { return ItemIterator(m_at++); }
  ItemIterator& operator--() {
    --m_at;
    return *this;
  }
  ItemIterator  operator--(int) { return ItemIterator(m_at--); }
  ItemIterator& operator+=(difference_type n) {
    m_at += n;
    return *this;
  }
  ItemIterator& operator-=(difference_type n) {
    m_at -= n;
    return *this;
  }
  ItemIterator         operator+(difference_type n) const { return ItemIterator(m_at + n); }
  ItemIterator         operator-(difference_type n) const { return ItemIterator(m_at - n); }
  friend ItemIterator  operator+(difference_type n, const ItemIterator& it) { return it + n; }
  difference_type      operator-(const ItemIterator& other) const { return m_at - other.m_at; }
  bool                 operator==(const ItemIterator& other) const = default;
  std::strong_ordering operator<=>(const ItemIterator& other) const { return m_at <=> other.m_at; }

private:
  Place m_at{};
};

/// Items its copies share one by one until one of them is changed (copy on write, an item at a time):
/// a model's vertex sets, which a reshaped figure's new model shares but for those it moved. Reading
/// never copies; a non-const access of an item shared with another copy copies that item first
/// (begin() copies them all), so the others stay as they were; replace() puts a new item in without
/// copying the old. Copies may be read on any thread; one is changed only by its owner.
template <class T>
class SharedItems {
  using Spine = std::vector<std::shared_ptr<T>>;

public:
  using value_type     = T;
  using size_type      = size_t;
  using iterator       = ItemIterator<typename Spine::iterator, T&>;
  using const_iterator = ItemIterator<typename Spine::const_iterator, const T&>;

  SharedItems() = default;
  SharedItems(std::initializer_list<T> items) {
    for(const T& value : items)
      push_back(value);
  }
  SharedItems& operator=(std::initializer_list<T> items) {
    m_spine.reset();
    for(const T& value : items)
      push_back(value);
    return *this;
  }

  size_t         size() const { return m_spine ? m_spine->size() : 0; }
  bool           empty() const { return size() == 0; }
  const T&       operator[](size_t i) const { return *(*m_spine)[i]; }
  const T&       front() const { return *m_spine->front(); }
  const T&       back() const { return *m_spine->back(); }
  const_iterator begin() const { return const_iterator(spineOrNone().begin()); }
  const_iterator end() const { return const_iterator(spineOrNone().end()); }
  const_iterator cbegin() const { return begin(); }
  const_iterator cend() const { return end(); }
  /// Item `i` itself: the same object in every copy that hasn't changed it
  std::shared_ptr<const T> item(size_t i) const { return (*m_spine)[i]; }

  T&       operator[](size_t i) { return own(spine()[i]); }
  T&       front() { return own(spine().front()); }
  T&       back() { return own(spine().back()); }
  iterator begin() {
    for(std::shared_ptr<T>& held : spine())
      own(held);
    return iterator(spine().begin());
  }
  iterator end() { return iterator(spine().end()); }
  /// Item `i` from now on, the one it was let go (not copied first)
  void replace(size_t i, T value) { spine()[i] = std::make_shared<T>(std::move(value)); }
  void push_back(T value) { spine().push_back(std::make_shared<T>(std::move(value))); }
  /// Adds `item` itself, shared with whoever holds it (another copy's, or one held apart: a model's
  /// vertices drawn as they are): it is copied before this one changes it, as any item shared is
  void share(std::shared_ptr<const T> item) {
    // never written through while another holds it: own() copies an item held twice first
    spine().push_back(std::const_pointer_cast<T>(std::move(item)));
  }
  template <class... Args>
  T& emplace_back(Args&&... args) {
    return *spine().emplace_back(std::make_shared<T>(T{std::forward<Args>(args)...}));
  }
  void pop_back() { spine().pop_back(); }
  /// Item `i` out, those after it moved down a place, every other copy keeping its own
  void erase(size_t i) {
    Spine& all = spine();
    all.erase(all.begin() + std::ptrdiff_t(i));
  }
  void reserve(size_t count) { spine().reserve(count); }
  void resize(size_t count) {
    Spine&       all = spine();
    const size_t was = all.size();
    all.resize(count);
    for(size_t i = was; i < count; ++i)
      all[i] = std::make_shared<T>();
  }
  void clear() { m_spine.reset(); }

private:
  const Spine& spineOrNone() const {
    static const Spine none;
    return m_spine ? *m_spine : none;
  }
  Spine& spine() {
    if(!m_spine)
      m_spine = std::make_shared<Spine>();
    else if(m_spine.use_count() > 1)
      m_spine = std::make_shared<Spine>(*m_spine);
    return *m_spine;
  }
  static T& own(std::shared_ptr<T>& held) {
    if(held.use_count() > 1)
      held = std::make_shared<T>(*held);
    return *held;
  }

  std::shared_ptr<Spine> m_spine;  // none while empty
};

}  // namespace fv::scene
