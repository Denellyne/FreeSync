#pragma once
#include <memory>
#include <mutex>
#include <utility>
template <typename T> class FSQueue {
public:
  FSQueue() noexcept = default;
  FSQueue(const FSQueue &) = delete;
  FSQueue(FSQueue &&other) noexcept
      : _head(std::exchange(other._head, nullptr)),
        _tail(std::exchange(other._tail, nullptr)) {}
  FSQueue &operator=(const FSQueue &) = delete;
  FSQueue &operator=(FSQueue &&) = default;

  auto operator<=>(const FSQueue &) const = default;
  constexpr bool empty() const noexcept {
    std::unique_lock lock(this->_mutex);
    return this->emptyUnsafe();
  }
  constexpr bool emptyUnsafe() const noexcept { return !this->_head; }
  T popUnsafe() & noexcept {
    std::shared_ptr<Node> node = this->_head;
    this->_head = this->_head->next;
    if (!this->_head)
      this->_tail.reset();

    return std::move(node->value);
  }
  T pop() & noexcept {
    std::unique_lock lock(this->_mutex);
    return this->popUnsafe();
  }
  constexpr void enqueue(T &&value) & noexcept {
    std::unique_lock lock(this->_mutex);
    return this->enqueueUnsafe(std::move(value));
  }
  constexpr void enqueueUnsafe(T &&value) & noexcept {
    if (!this->_head) {
      this->_head = std::make_shared<Node>(std::move(value));
      this->_tail = this->_head;
    } else {
      std::shared_ptr<Node> node = std::make_shared<Node>(std::move(value));
      this->_tail->next = node;
      this->_tail = this->_tail->next;
    }
  }

private:
  struct Node {
    Node() = delete;
    Node(const Node &) = delete;
    Node(Node &&) noexcept = default;
    Node &operator=(const Node &) = delete;
    Node &operator=(Node &&) noexcept = default;
    Node(T &&v) noexcept : value(std::move(v)) {}
    auto operator<=>(const Node &) const = default;

    std::shared_ptr<Node> next = nullptr;
    T value;
  };
  std::shared_ptr<Node> _head;
  std::shared_ptr<Node> _tail;
  mutable std::mutex _mutex;
};
