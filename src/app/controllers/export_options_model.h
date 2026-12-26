#pragma once

#include <cutpro/export/encoders/encoder_support.h>
#include <cutpro/export/presets/export_options.h>

#include <QObject>
#include <QString>
#include <QVariantList>

#include <thread>
#include <vector>

namespace cutpro::app {

// The choices of the export and the convert window. Finds out in the background which of them this
// computer can encode while a window is open.
class ExportOptionsModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString container READ container WRITE setContainer NOTIFY changed)
    Q_PROPERTY(QString codec READ codec WRITE setCodec NOTIFY changed)
    Q_PROPERTY(QString resolution READ resolution WRITE setResolution NOTIFY changed)
    Q_PROPERTY(QString frameRate READ frameRate WRITE setFrameRate NOTIFY changed)
    Q_PROPERTY(QString rateMode READ rateMode WRITE setRateMode NOTIFY changed)
    Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY changed)
    Q_PROPERTY(double bitrateMbps READ bitrateMbps WRITE setBitrateMbps NOTIFY changed)
    Q_PROPERTY(double fileMegabytes READ fileMegabytes WRITE setFileMegabytes NOTIFY changed)
    Q_PROPERTY(QString audioKbps READ audioKbps WRITE setAudioKbps NOTIFY changed)
    Q_PROPERTY(bool includeAudio READ includeAudio WRITE setIncludeAudio NOTIFY changed)
    Q_PROPERTY(bool hasPicture READ hasPicture NOTIFY changed)
    Q_PROPERTY(bool ratePicked READ ratePicked NOTIFY changed)
    Q_PROPERTY(bool compressedSound READ compressedSound NOTIFY changed)
    Q_PROPERTY(QString qualityText READ qualityText NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(QString sizeText READ sizeText NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(QString suggestedCodec READ suggestedCodec NOTIFY changed)
    Q_PROPERTY(QString suggestedCodecLabel READ suggestedCodecLabel NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    // Lists of {value, label, available}
    Q_PROPERTY(QVariantList containers READ containers CONSTANT)
    Q_PROPERTY(QVariantList codecs READ codecs NOTIFY choicesChanged)
    Q_PROPERTY(QVariantList resolutions READ resolutions NOTIFY choicesChanged)
    Q_PROPERTY(QVariantList frameRates READ frameRates NOTIFY choicesChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY choicesChanged)

public:
    // `sourceWord` names the choice that keeps the size and rate, such as "Project"
    explicit ExportOptionsModel(QString sourceWord, bool sourceIsFile = false, QObject* parent = nullptr);
    ~ExportOptionsModel() override;

    [[nodiscard]] const export_engine::ExportOptions& options() const noexcept { return options_; }
    void setOptions(const export_engine::ExportOptions& options);
    void setSource(const export_engine::ExportSource& source);
    // Checks run only while this is on, so that nothing is tried at the start of the app.
    void setActive(bool active);
    void shutdown();

    [[nodiscard]] QString container() const;
    void setContainer(const QString& value);
    [[nodiscard]] QString codec() const;
    void setCodec(const QString& value);
    [[nodiscard]] QString resolution() const { return QString::number(options_.shortSide); }
    void setResolution(const QString& value);
    [[nodiscard]] QString frameRate() const;
    void setFrameRate(const QString& value);
    [[nodiscard]] QString rateMode() const;
    void setRateMode(const QString& value);
    [[nodiscard]] int quality() const noexcept { return options_.quality; }
    void setQuality(int value);
    [[nodiscard]] double bitrateMbps() const noexcept { return options_.bitrateMbps; }
    void setBitrateMbps(double value);
    [[nodiscard]] double fileMegabytes() const noexcept { return options_.fileMegabytes; }
    void setFileMegabytes(double value);
    [[nodiscard]] QString audioKbps() const { return QString::number(options_.audioKbps); }
    void setAudioKbps(const QString& value);
    [[nodiscard]] bool includeAudio() const noexcept { return options_.includeAudio; }
    void setIncludeAudio(bool on);

    [[nodiscard]] bool hasPicture() const noexcept { return !options_.audioOnly(); }
    [[nodiscard]] bool ratePicked() const noexcept;
    [[nodiscard]] bool compressedSound() const noexcept;
    [[nodiscard]] QString qualityText() const;
    [[nodiscard]] QString summary() const;
    [[nodiscard]] QString sizeText() const;
    // Why this cannot be exported, or nothing
    [[nodiscard]] QString problem() const;
    [[nodiscard]] QString suggestedCodec() const;
    [[nodiscard]] QString suggestedCodecLabel() const;
    Q_INVOKABLE void useSuggestedCodec();
    // What the choices do not bring, or nothing
    [[nodiscard]] QString note() const;
    [[nodiscard]] QVariantList containers() const;
    [[nodiscard]] QVariantList codecs() const { return codecs_; }
    [[nodiscard]] QVariantList resolutions() const { return resolutions_; }
    [[nodiscard]] QVariantList frameRates() const { return frameRates_; }
    [[nodiscard]] bool checking() const noexcept { return checking_; }

Q_SIGNALS:
    void changed();
    void choicesChanged();

private:
    [[nodiscard]] export_engine::UnsupportedEncoderAdvice currentEncoderAdvice() const;
    void apply(export_engine::ExportOptions next);
    void refresh();
    void checkSupport();

    QString sourceWord_;
    bool sourceIsFile_ = false;
    export_engine::ExportOptions options_;
    export_engine::ExportSource source_;
    QVariantList codecs_;
    QVariantList resolutions_;
    QVariantList frameRates_;
    std::vector<export_engine::EncoderQuestion> questions_; // Behind the choices on screen, current one first
    bool active_ = false;
    bool checking_ = false;
    std::jthread worker_;
};

[[nodiscard]] QString fileSizeText(std::uint64_t bytes);
[[nodiscard]] QString durationText(double seconds);
[[nodiscard]] QString frameRateText(const core::Rational& rate);

} // namespace cutpro::app
