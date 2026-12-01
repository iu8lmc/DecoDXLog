#include "core/SharedSerials.h"

#include <QtGlobal>
#include <limits>

namespace decolog::core {

void SharedSerials::note(int serial)
{
    if (serial > m_max)
        m_max = serial;
}

void SharedSerials::markUsed(int serial)
{
    if (serial<=0) return;
    note(serial); m_issued.insert(serial);
    if (m_reserved==serial) m_reserved=0;
}

bool SharedSerials::restorePersistedHighWater(int serial)
{
    if (serial<0) return false;
    m_persistedHighWater=qMax(m_persistedHighWater,serial);
    note(m_persistedHighWater);
    if (m_reserved>0 && m_reserved<=m_persistedHighWater) m_reserved=0;
    return true;
}

bool SharedSerials::noteRemote(int serial)
{
    const bool collision = serial > 0 && m_issued.contains(serial);
    if (collision)
        m_collision = true;
    note(serial);
    return collision;
}

int SharedSerials::serve()
{
    if (m_max >= std::numeric_limits<int>::max()-1 || m_next >= std::numeric_limits<int>::max()) return 0;
    const int n = qMax(m_next, m_max + 1);
    m_next = n + 1;
    note(n);
    m_issued.insert(n);
    return n;
}

bool SharedSerials::isServer(const QString& me, const QStringList& others)
{
    for (const QString& id : others) {
        if (id < me)
            return false;
    }
    return true;
}

int SharedSerials::take(int localNext, bool server, bool online)
{
    if (localNext<=0 || localNext>=std::numeric_limits<int>::max()) return 0;
    if (online && server) {
        // Advance the allocator before serving: the returned value must be the
        // value actually recorded as issued, including a higher local counter.
        note(localNext - 1);
        return serve();
    }
    if (m_reserved >= std::numeric_limits<int>::max()) { m_reserved=0; return 0; }
    if (m_reserved<=0 && m_max>=std::numeric_limits<int>::max()-1) return 0;
    int n = m_reserved > 0 ? m_reserved : qMax(localNext, m_max + 1);
    m_reserved = 0;
    note(n);
    m_issued.insert(n);
    return n;
}

void SharedSerials::reserve(int serial)
{
    if (serial<=0 || serial>=std::numeric_limits<int>::max() || serial<=m_persistedHighWater || m_issued.contains(serial)) return;
    note(serial);
    // Keep the first unused grant; later replies may be delayed or reordered.
    if (m_reserved>0) return;
    m_reserved = serial;
}

} // namespace decolog::core
