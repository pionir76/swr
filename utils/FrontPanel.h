#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <memory>

namespace DataCollection::Store   { class DeviceList; }
namespace DataCollection::Polling { class PollingManager; }

namespace Util {

//--------------------------------------------------------------------//
// Front panel: the NG and OK lamps and the reset switch.
// Hardware: meta-swr docs/hardware.md ("전면 LED", "리셋 스위치").
//
//   NG  red    gpio48  Low = on
//   OK  green  gpio49  Low = on
//   reset      gpio50  input, Low = pressed (47k pull-up)
//
// Lamps
//   start      NG and OK blink together 3 times (0.3 s), then:
//   OK         polling runs and no enabled device is in communication
//              alarm (Model::kCommAlarmAfterFailures failed cycles)
//   NG         polling runs and at least one enabled device is in alarm
//   both off   polling stopped, or the application is not running
//   activity   OK flips for 0.2 s when an upper Modbus master is served,
//              at most every 0.5 s
//   reset      NG and OK blink together 3 times fast (0.2 s), then both
//              stay off until the device reboots (network reset). If the
//              reset fails, the lamps show the status again after the blink.
//   lamp test  NG and OK blink together every 0.5 s while the production
//              test asks for it (setLampTest, SR_TEST_MODE builds only),
//              then the status again.
//
// Reset switch
//   Held for kResetHoldMs (5 s) → resetHeld() once per press. A press is
//   counted only after the switch has been seen released, so a switch
//   stuck or held during start-up does nothing.
//
// Runs on the main thread. Without the GPIO files (not the target board)
// the panel stays inactive and logs that once.
//--------------------------------------------------------------------//
class FrontPanel : public QObject
{
    Q_OBJECT
public:
    static constexpr int kResetHoldMs = 5000;

    FrontPanel(std::shared_ptr<DataCollection::Store::DeviceList> devices,
               DataCollection::Polling::PollingManager *polling,
               QObject *parent = nullptr);
    ~FrontPanel() override;

    void start();
    void stop();             // both lamps off; the switch is no longer read

    void indicateReset();    // fast blink, shown while the reset runs
    void endReset();         // the reset failed: back to the status after the blink
#ifdef SR_TEST_MODE
    void setLampTest(bool on);   // production test (TestModeServer)
#endif

public slots:
    void onActivity();       // an upper Modbus master was served

signals:
    void resetHeld();

private:
    enum class Mode { Startup, Normal, Reset };

    void tick();
    void updateStatus();
    void setLamps(bool ng, bool ok);

    std::shared_ptr<DataCollection::Store::DeviceList> m_devices;
    DataCollection::Polling::PollingManager           *m_polling;

    QTimer        m_timer;
    QElapsedTimer m_clock;
    bool          m_available = false;
    Mode          m_mode      = Mode::Startup;
    qint64        m_modeStart = 0;
    bool          m_resetEnds = false;   // leave Mode::Reset once the blink is over
#ifdef SR_TEST_MODE

    // Lamp test (production test)
    bool          m_lampTest      = false;
    qint64        m_lampTestStart = 0;
#endif

    // Lamp state wanted from the device status (updated every 0.5 s)
    bool          m_wantNg = false;
    bool          m_wantOk = false;
    qint64        m_lastStatus = -1000;

    // Activity blink
    bool          m_activity     = false;
    qint64        m_lastBlink    = -1000;
    qint64        m_blinkUntil   = -1;

    // Last values written (-1 = unknown) so a file is written only on change
    int           m_ngWritten = -1;
    int           m_okWritten = -1;

    // Reset switch
    bool          m_armed     = false;
    qint64        m_pressedAt = -1;
    bool          m_fired     = false;
};

} // namespace Util
