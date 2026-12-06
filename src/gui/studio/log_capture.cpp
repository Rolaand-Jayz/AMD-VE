#include "log_capture.hpp"

#include <iostream>
#include <mutex>
#include <streambuf>
#include <string>

namespace studio {

class LogCapture::TeeBuf final : public std::streambuf {
  public:
    TeeBuf(std::streambuf* original, LogCapture* owner) : original_(original), owner_(owner) {}

  protected:
    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof())) {
            return traits_type::not_eof(ch);
        }
        const char c = traits_type::to_char_type(ch);
        std::lock_guard<std::mutex> lock(mutex_);
        if (original_ != nullptr) original_->sputc(c);
        append(&c, 1);
        return ch;
    }

    std::streamsize xsputn(const char* s, std::streamsize n) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (original_ != nullptr) original_->sputn(s, n);
        append(s, n);
        return n;
    }

    int sync() override {
        std::lock_guard<std::mutex> lock(mutex_);
        return original_ != nullptr ? original_->pubsync() : 0;
    }

  private:
    // Called with mutex_ held. Splits on \n and \r (progress lines rewrite
    // themselves with \r) and emits each non-empty line.
    void append(const char* s, std::streamsize n) {
        for (std::streamsize i = 0; i < n; ++i) {
            const char c = s[i];
            if (c == '\n' || c == '\r') {
                if (!pending_.empty()) {
                    emit owner_->line(QString::fromUtf8(pending_.data(),
                                                        static_cast<qsizetype>(pending_.size())));
                    pending_.clear();
                }
            } else if (pending_.size() < 8192) {
                pending_.push_back(c);
            }
        }
    }

    std::streambuf* original_;
    LogCapture* owner_;
    std::mutex mutex_;
    std::string pending_;
};

LogCapture::LogCapture(QObject* parent)
    : QObject(parent),
      outBuf_(std::make_unique<TeeBuf>(std::cout.rdbuf(), this)),
      errBuf_(std::make_unique<TeeBuf>(std::cerr.rdbuf(), this)) {
    oldOut_ = std::cout.rdbuf(outBuf_.get());
    oldErr_ = std::cerr.rdbuf(errBuf_.get());
}

LogCapture::~LogCapture() {
    std::cout.flush();
    std::cerr.flush();
    std::cout.rdbuf(oldOut_);
    std::cerr.rdbuf(oldErr_);
}

}  // namespace studio
