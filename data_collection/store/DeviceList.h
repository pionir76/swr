#pragma once

#include <QHash>
#include <QList>
#include <QMutex>

#include "../model/DeviceModels.h"

namespace DataCollection {
namespace Store {

class DeviceList
{
public:
    void reset(const QList<Model::DeviceInfo>& devices);
    void updateStatus(int deviceId, const Model::DeviceInfo::Status& status);
    void add(const Model::DeviceInfo& device);
    void update(const Model::DeviceInfo& device);
    void remove(int deviceId);

    Model::DeviceInfo get(int deviceId) const;   // throws std::out_of_range for an unknown id
    bool contains(int deviceId) const;
    QList<Model::DeviceInfo> getAll() const;
    Model::RegisterConfig findByRegisterId(int id, bool &found) const;
    Model::RegisterConfig findByUnifiedAddress(int unifiedAddress, bool &found) const;

    bool isEnabled(int deviceId) const;   // unknown id counts as enabled

    // Writes are taken only while polling runs: false (nothing queued) when
    // polling is stopped, so a stale write cannot reach a device on restart.
    bool enqueueWrite(int deviceId, Model::WriteRequest req);
    QList<Model::WriteRequest> takeWrites(int deviceId);
    // Put writes that must wait for the next cycle back ahead of newer ones.
    void requeueWritesFront(int deviceId, const QList<Model::WriteRequest> &writes);
    // Polling start/stop: open or close the queue. Closing drops what is queued.
    void setAcceptingWrites(bool accepting);
    bool acceptingWrites() const;

private:
    mutable QMutex m_mutex;
    QHash<int, Model::DeviceInfo> m_devices;
    QHash<int, QList<Model::WriteRequest>> m_writes;
    bool m_acceptingWrites = false;
};

} // namespace Store
} // namespace DataCollection
