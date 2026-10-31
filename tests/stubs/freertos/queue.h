#pragma once
#include <cstring>
#include <deque>
#include <vector>
struct TestQueue { size_t capacity, item_size; std::deque<std::vector<uint8_t>> data; };
using QueueHandle_t = TestQueue *;
inline QueueHandle_t xQueueCreate(size_t count, size_t size) { return new TestQueue{count, size, {}}; }
inline int xQueueSend(QueueHandle_t q, const void *data, unsigned) {
    if (q->data.size() >= q->capacity) return 0;
    auto *p = static_cast<const uint8_t *>(data);
    q->data.emplace_back(p, p + q->item_size);
    return 1;
}
inline int xQueueReceive(QueueHandle_t q, void *out, unsigned) {
    if (q->data.empty()) return 0;
    std::memcpy(out, q->data.front().data(), q->item_size); q->data.pop_front(); return 1;
}
inline void xQueueReset(QueueHandle_t q) { q->data.clear(); }
inline void vQueueDelete(QueueHandle_t q) { delete q; }
