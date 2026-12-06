#pragma once

#include <iosfwd>
#include <memory>

#include <QObject>
#include <QString>

namespace studio {

// Mirrors std::cout and std::cerr into the window's Log tab while still
// writing to the original streams. The enhancement pipeline reports its
// detail (model compile output, backend selection, fallbacks) on those
// streams, so this is what makes a failure explainable from inside the GUI.
//
// Lines are emitted from whichever thread wrote them; connect with a queued
// (or auto) connection.
class LogCapture final : public QObject {
    Q_OBJECT
  public:
    explicit LogCapture(QObject* parent = nullptr);
    ~LogCapture() override;

    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;

  signals:
    void line(const QString& text);

  private:
    class TeeBuf;
    std::unique_ptr<TeeBuf> outBuf_;
    std::unique_ptr<TeeBuf> errBuf_;
    std::streambuf* oldOut_ = nullptr;
    std::streambuf* oldErr_ = nullptr;
};

}  // namespace studio
