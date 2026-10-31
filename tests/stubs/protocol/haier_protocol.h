#pragma once
// Deterministic protocol adapter for testing the UART service's state machine.
// Wire framing/checksums/CRC are tested separately against the real upstream transport.
#include <functional>
#include <map>
#include <vector>
#include "protocol/haier_message.h"
#include "transport/protocol_transport.h"
namespace haier_protocol {
enum class HandlerError { HANDLER_OK, UNSUPPORTED_MESSAGE, UNEXPECTED_MESSAGE, UNSUPPORTED_SUBCOMMAND,
    WRONG_MESSAGE_STRUCTURE, RUNTIME_ERROR, UNKNOWN_ERROR, INVALID_ANSWER };
class ProtocolHandler {
    using Answer = std::function<HandlerError(FrameType, FrameType, const uint8_t *, size_t)>;
    using Timeout = std::function<HandlerError(FrameType)>;
    using Message = std::function<HandlerError(FrameType, const uint8_t *, size_t)>;
    Answer answer_;
    Timeout timeout_;
    std::map<FrameType, Message> messages_;
    bool waiting_ = false;
public:
    inline static ProtocolHandler *last;
    std::vector<HaierMessage> sent;
    std::vector<bool> crcs;
    int confirmations = 0;
    long long timeout_ms = 0;
    explicit ProtocolHandler(ProtocolStream &) { last = this; }
    void set_answer_timeout(long long ms) { timeout_ms = ms; }
    void set_cooldown_interval(long long) {}
    void set_default_answer_handler(Answer h) { answer_ = h; }
    void set_default_timeout_handler(Timeout h) { timeout_ = h; }
    void set_message_handler(FrameType type, Message h) { messages_[type] = h; }
    void send_message(const HaierMessage &m, bool crc) { sent.push_back(m); crcs.push_back(crc); waiting_ = true; }
    void send_answer(const HaierMessage &) { ++confirmations; }
    size_t get_outgoing_queue_size() const { return 0; }
    bool is_waiting_for_answer() const { return waiting_; }
    void loop() {}
    HandlerError reply(FrameType type, const std::vector<uint8_t> &data = {}) {
        waiting_ = false;
        return answer_(sent.back().get_frame_type(), type, data.data(), data.size());
    }
    void timeout() { waiting_ = false; timeout_(sent.back().get_frame_type()); }
    HandlerError unsolicited(FrameType type, const std::vector<uint8_t> &data) { return messages_.at(type)(type, data.data(), data.size()); }
};
}
