#include "LlmBridgeConnection.h"

#include "Log.h"

#include <boost/asio/post.hpp>
#include <boost/beast/websocket/stream.hpp>

#include <algorithm>
#include <chrono>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
using tcp = boost::asio::ip::tcp;

LlmBridgeConnection::LlmBridgeConnection(LlmBridgeConfig config)
    : config_(std::move(config)),
      workGuard_(asio::make_work_guard(ioc_)),
      resolver_(ioc_),
      reconnectTimer_(ioc_),
      currentBackoffMs_(config_.reconnectMinMs)
{
}

LlmBridgeConnection::~LlmBridgeConnection()
{
    Stop();
}

void LlmBridgeConnection::Start()
{
    if (running_.exchange(true))
        return;

    ioThread_ = std::thread([this]()
    {
        DoResolveAndConnect();
        ioc_.run();
    });
}

void LlmBridgeConnection::Stop()
{
    if (!running_.exchange(false))
        return;

    workGuard_.reset();
    asio::post(ioc_, [this]()
    {
        boost::beast::error_code ec;
        reconnectTimer_.cancel();
        if (ws_)
        {
            ws_->close(websocket::close_code::going_away, ec);
        }
        ioc_.stop();
    });

    if (ioThread_.joinable())
        ioThread_.join();

    connected_.store(false);
}

void LlmBridgeConnection::Send(std::string frame)
{
    if (!running_.load())
        return;

    asio::post(ioc_, [this, frame = std::move(frame)]() mutable
    {
        writeQueue_.push_back(std::move(frame));
        if (!writeInProgress_)
            DoWrite();
    });
}

bool LlmBridgeConnection::PollInbound(std::string& outFrame)
{
    std::lock_guard<std::mutex> lock(inboundMutex_);
    if (inbound_.empty())
        return false;

    outFrame = std::move(inbound_.front());
    inbound_.pop_front();
    return true;
}

void LlmBridgeConnection::DoResolveAndConnect()
{
    ws_ = std::make_unique<websocket::stream<beast::tcp_stream>>(ioc_);

    resolver_.async_resolve(config_.gatewayHost, std::to_string(config_.gatewayPort),
        [this](beast::error_code ec, tcp::resolver::results_type results)
        {
            OnResolve(ec, results);
        });
}

void LlmBridgeConnection::OnResolve(beast::error_code ec, tcp::resolver::results_type results)
{
    if (ec)
    {
        LOG_ERROR("modules.llmbridge", "[LlmBridge] resolve({}) failed: {}", config_.gatewayHost, ec.message());
        ScheduleReconnect();
        return;
    }

    beast::get_lowest_layer(*ws_).expires_after(std::chrono::seconds(10));
    beast::get_lowest_layer(*ws_).async_connect(results,
        [this](beast::error_code ec2, tcp::resolver::results_type::endpoint_type ep)
        {
            OnConnect(ec2, ep);
        });
}

void LlmBridgeConnection::OnConnect(beast::error_code ec, tcp::resolver::results_type::endpoint_type ep)
{
    if (ec)
    {
        LOG_ERROR("modules.llmbridge", "[LlmBridge] connect to {}:{} failed: {}", config_.gatewayHost, config_.gatewayPort, ec.message());
        ScheduleReconnect();
        return;
    }

    beast::get_lowest_layer(*ws_).expires_never();
    ws_->set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
    ws_->set_option(websocket::stream_base::decorator(
        [](websocket::request_type& req)
        {
            req.set(boost::beast::http::field::user_agent, "mod-llm-bridge");
        }));

    std::string hostHeader = config_.gatewayHost + ":" + std::to_string(ep.port());
    ws_->async_handshake(hostHeader, config_.gatewayPath,
        [this](beast::error_code ec2)
        {
            OnHandshake(ec2);
        });
}

void LlmBridgeConnection::OnHandshake(beast::error_code ec)
{
    if (ec)
    {
        LOG_ERROR("modules.llmbridge", "[LlmBridge] websocket handshake failed: {}", ec.message());
        ScheduleReconnect();
        return;
    }

    LOG_INFO("modules.llmbridge", "[LlmBridge] connected to gateway ws://{}:{}{}", config_.gatewayHost, config_.gatewayPort, config_.gatewayPath);

    connected_.store(true);
    currentBackoffMs_ = config_.reconnectMinMs;

    ws_->text(true);
    DoRead();

    if (!writeQueue_.empty() && !writeInProgress_)
        DoWrite();
}

void LlmBridgeConnection::DoRead()
{
    ws_->async_read(readBuffer_,
        [this](beast::error_code ec, std::size_t bytesTransferred)
        {
            OnRead(ec, bytesTransferred);
        });
}

void LlmBridgeConnection::OnRead(beast::error_code ec, std::size_t /*bytesTransferred*/)
{
    if (ec)
    {
        if (running_.load())
            LOG_ERROR("modules.llmbridge", "[LlmBridge] read error: {}", ec.message());
        connected_.store(false);
        if (running_.load())
            ScheduleReconnect();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(inboundMutex_);
        inbound_.push_back(beast::buffers_to_string(readBuffer_.data()));
    }
    readBuffer_.consume(readBuffer_.size());

    DoRead();
}

void LlmBridgeConnection::DoWrite()
{
    if (writeQueue_.empty() || !connected_.load())
    {
        writeInProgress_ = false;
        return;
    }

    writeInProgress_ = true;
    ws_->async_write(asio::buffer(writeQueue_.front()),
        [this](beast::error_code ec, std::size_t bytesTransferred)
        {
            OnWrite(ec, bytesTransferred);
        });
}

void LlmBridgeConnection::OnWrite(beast::error_code ec, std::size_t /*bytesTransferred*/)
{
    if (ec)
    {
        LOG_ERROR("modules.llmbridge", "[LlmBridge] write error: {}", ec.message());
        writeInProgress_ = false;
        connected_.store(false);
        if (running_.load())
            ScheduleReconnect();
        return;
    }

    writeQueue_.pop_front();
    DoWrite();
}

void LlmBridgeConnection::ScheduleReconnect()
{
    if (!running_.load())
        return;

    connected_.store(false);

    auto delay = std::chrono::milliseconds(currentBackoffMs_);
    currentBackoffMs_ = std::min(currentBackoffMs_ * 2, config_.reconnectMaxMs);

    reconnectTimer_.expires_after(delay);
    reconnectTimer_.async_wait([this](beast::error_code ec)
    {
        OnReconnectTimer(ec);
    });
}

void LlmBridgeConnection::OnReconnectTimer(beast::error_code ec)
{
    if (ec == asio::error::operation_aborted || !running_.load())
        return;

    DoResolveAndConnect();
}
