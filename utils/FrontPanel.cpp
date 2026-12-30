#include "FrontPanel.h"

#include <QFile>
#include <QThread>

#include "Logger.h"
#include "../data_collection/model/DeviceModels.h"
#include "../data_collection/polling/PollingManager.h"
#include "../data_collection/store/DeviceList.h"

namespace Util {

namespace {

constexpr int kGpioNg    = 48;
constexpr int kGpioReady = 49;   // printed RDY, "OK" in the hardware doc
constexpr int kGpioReset = 50;

constexpr int    kTickMs          = 100;
constexpr int    kStartupHalfMs   = 300;   // 3 blinks = 6 half periods
constexpr int    kResetHalfMs     = 200;
constexpr int    kBlinkMs         = 200;
constexpr int    kBlinkGapMs      = 500;
constexpr int    kStatusEveryMs   = 500;
constexpr int    kLampTestHalfMs  = 500;

QString gpioPath(int gpio, const char *file)
{
    return QStringLiteral("/sys/class/gpio/gpio%1/%2").arg(gpio).arg(QLatin1String(file));
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

// Exports the pin if needed and sets its direction. "high" makes an output
// that starts high, which is "off" for the lamps.
bool setupGpio(int gpio, const QByteArray &direction)
{
    if (!QFile::exists(gpioPath(gpio, "value"))
        && !writeFile(QStringLiteral("/sys/class/gpio/export"), QByteArray::number(gpio)))
        return false;

    // The attribute files can appear a moment after the export.
    for (int i = 0; i < 20; ++i) {
        if (writeFile(gpioPath(gpio, "direction"), direction))
            return true;
        QThread::msleep(10);
    }
    return false;
}

// -1 when the value cannot be read
int readGpio(int gpio)
{
    QFile f(gpioPath(gpio, "value"));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    const QByteArray v = f.read(1);
    return v == "0" ? 0 : v == "1" ? 1 : -1;
}

} // namespace

FrontPanel::FrontPanel(std::shared_ptr<DataCollection::Store::DeviceList> devices,
                       DataCollection::Polling::PollingManager *polling,
                       QObject *parent)
    : QObject(parent)
    , m_devices(std::move(devices))
    , m_polling(polling)
{
    m_timer.setInterval(kTickMs);
    connect(&m_timer, &QTimer::timeout, this, &FrontPanel::tick);
}

FrontPanel::~FrontPanel()
{
    stop();
}

void FrontPanel::start()
{
    m_available = setupGpio(kGpioNg, "high")
               && setupGpio(kGpioReady, "high")
               && setupGpio(kGpioReset, "in");
    if (!m_available) {
        Logger::warning(QStringLiteral("Front panel GPIO not available; lamps and reset switch inactive"));
        return;
    }

    m_clock.start();
    m_mode      = Mode::Startup;
    m_modeStart = 0;
    m_timer.start();
}

void FrontPanel::stop()
{
    m_timer.stop();
    if (m_available)
        setLamps(false, false);
}

void FrontPanel::indicateReset()
{
    if (!m_available)
        return;
    m_mode      = Mode::Reset;
    m_modeStart = m_clock.elapsed();
    m_resetEnds = false;
    tick();
}

void FrontPanel::endReset()
{
    if (m_mode == Mode::Reset)
        m_resetEnds = true;
}

void FrontPanel::setLampTest(bool on)
{
    if (on == m_lampTest || !m_available)
        return;
    m_lampTest = on;
    if (on)
        m_lampTestStart = m_clock.elapsed();
    else
        m_lastStatus = m_clock.elapsed() - kStatusEveryMs;   // show the status right away
    tick();
}

void FrontPanel::onActivity()
{
    m_activity = true;
}

void FrontPanel::tick()
{
    const qint64 now = m_clock.elapsed();

    //-----------------------------------------------------------//
    // Reset switch: counted in every mode but Reset
    //-----------------------------------------------------------//
    const int sw = readGpio(kGpioReset);
    if (sw == 1) {
        m_armed     = true;
        m_pressedAt = -1;
        m_fired     = false;
    } else if (sw == 0 && m_armed && !m_fired && m_mode != Mode::Reset) {
        if (m_pressedAt < 0)
            m_pressedAt = now;
        else if (now - m_pressedAt >= kResetHoldMs) {
            m_fired = true;
            emit resetHeld();
            return;   // the handler set the lamps (indicateReset)
        }
    }

    //-----------------------------------------------------------//
    // Lamps
    //-----------------------------------------------------------//
    switch (m_mode) {
    case Mode::Startup: {
        const qint64 half = (now - m_modeStart) / kStartupHalfMs;
        if (half >= 6) {
            m_mode = Mode::Normal;
            break;
        }
        const bool on = (half % 2) == 0;
        setLamps(on, on);
        return;
    }
    case Mode::Reset: {
        const qint64 half = (now - m_modeStart) / kResetHalfMs;
        if (half >= 6 && m_resetEnds) {
            // The switch counts again once it has been released.
            m_mode       = Mode::Normal;
            m_resetEnds  = false;
            m_lastStatus = now - kStatusEveryMs;   // show the status right away
            break;
        }
        const bool on = half < 6 && (half % 2) == 0;
        setLamps(on, on);
        return;
    }
    case Mode::Normal:
        break;
    }

    if (m_lampTest) {
        const bool on = ((now - m_lampTestStart) / kLampTestHalfMs) % 2 == 0;
        setLamps(on, on);
        return;
    }

    if (now - m_lastStatus >= kStatusEveryMs) {
        m_lastStatus = now;
        updateStatus();
    }

    if (m_activity) {
        m_activity = false;
        if (now - m_lastBlink >= kBlinkGapMs) {
            m_lastBlink  = now;
            m_blinkUntil = now + kBlinkMs;
        }
    }

    // READY is on whenever the application runs; the activity blink turns it
    // off for a moment.
    const bool blinking = now < m_blinkUntil;
    setLamps(m_wantNg, !blinking);
}

void FrontPanel::updateStatus()
{
    if (!m_polling || !m_polling->isRunning()) {
        m_wantNg = false;
        return;
    }

    bool alarm = false;
    for (const auto &device : m_devices->getAll()) {
        if (device.enabled
            && device.status.consecutiveErrors >= DataCollection::Model::kCommAlarmAfterFailures) {
            alarm = true;
            break;
        }
    }
    m_wantNg = alarm;
}

void FrontPanel::setLamps(bool ng, bool ready)
{
    // Low = on
    const int ngValue    = ng ? 0 : 1;
    const int readyValue = ready ? 0 : 1;
    if (ngValue != m_ngWritten && writeFile(gpioPath(kGpioNg, "value"), QByteArray::number(ngValue)))
        m_ngWritten = ngValue;
    if (readyValue != m_readyWritten
        && writeFile(gpioPath(kGpioReady, "value"), QByteArray::number(readyValue)))
        m_readyWritten = readyValue;
}

} // namespace Util
