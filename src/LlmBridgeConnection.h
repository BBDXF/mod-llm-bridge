#ifndef LLM_BRIDGE_CONNECTION_H
#define LLM_BRIDGE_CONNECTION_H

#include "LlmBridgeConfig.h"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// Maintains a single persistent WebSocket connection to the gateway, with
// automatic exponential-backoff reconnection. Everything that touches the
// socket (connect/read/write) runs on one dedicated thread driving a single
// boost::asio::io_context, so there is never more than one handler in flight
// at a time and no locking is needed around the socket itself.
//
// Thread-safety contract:
//   - Send() may be called from any thread (the game/main thread calls it);
//     it marshals the actual write onto the io thread via io_context::post.
//   - PollInbound() must only be called from the main thread, once per tick.
//     It drains inbound_, guarded by inboundMutex_ (io thread pushes on
//     every completed read, main thread pops once per tick). A plain
//     mutex is plenty here: at most one push and one pop happen per world
//     tick, nowhere near contended enough to justify a lock-free queue (and
//     this avoids depending on mod-ale's internal vendored copy of
//     rigtorp::SPSCQueue, which lives on the same shared include path and
//     would clash if this module vendored its own copy of the same header).
class LlmBridgeConnection
{
public:
    explicit LlmBridgeConnection(LlmBridgeConfig config);
    ~LlmBridgeConnection();

    LlmBridgeConnection(LlmBridgeConnection const&) = delete;
    LlmBridgeConnection& operator=(LlmBridgeConnection const&) = delete;

    void Start();
    void Stop();

    // Thread-safe. Enqueues a frame to be sent; silently dropped if Stop()
    // has already been called. If the socket isn't open yet (still
    // connecting/reconnecting), the frame is queued and flushed as soon as
    // the handshake completes.
    void Send(std::string frame);

    // Main-thread only. Pops one inbound text frame, if any. Returns false
    // (and leaves outFrame untouched) when the queue is empty.
    bool PollInbound(std::string& outFrame);

    bool IsConnected() const { return connected_.load(); }

private:
    void IoThreadMain();
    void DoResolveAndConnect();
    void OnResolve(boost::beast::error_code ec, boost::asio::ip::tcp::resolver::results_type results);
    void OnConnect(boost::beast::error_code ec, boost::asio::ip::tcp::resolver::results_type::endpoint_type ep);
    void OnHandshake(boost::beast::error_code ec);
    void DoRead();
    void OnRead(boost::beast::error_code ec, std::size_t bytesTransferred);
    void DoWrite();
    void OnWrite(boost::beast::error_code ec, std::size_t bytesTransferred);
    void ScheduleReconnect();
    void OnReconnectTimer(boost::beast::error_code ec);

    LlmBridgeConfig config_;

    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> workGuard_;
    boost::asio::ip::tcp::resolver resolver_;
    // Rebuilt in DoResolveAndConnect() on every (re)connect attempt: Beast's
    // websocket::stream doesn't support being reconnected after a close/error,
    // so each attempt gets a brand new stream object rather than trying to
    // reset the existing one in place.
    std::unique_ptr<boost::beast::websocket::stream<boost::beast::tcp_stream>> ws_;
    boost::asio::steady_timer reconnectTimer_;
    boost::beast::flat_buffer readBuffer_;

    std::thread ioThread_;
    std::atomic_bool running_{false};
    std::atomic_bool connected_{false};
    uint32_t currentBackoffMs_;

    std::deque<std::string> writeQueue_; // only ever touched on the io thread
    bool writeInProgress_ = false;

    std::mutex inboundMutex_;
    std::deque<std::string> inbound_; // io thread pushes, main thread pops (PollInbound)
};

#endif // LLM_BRIDGE_CONNECTION_H
