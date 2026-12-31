#include "DetectionReceiver.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>
#include <QUdpSocket>

DetectionReceiver::DetectionReceiver(QObject *parent, bool listen)
    : QObject(parent)
{
    if (listen) {
        m_socket = new QUdpSocket(this);
        if (m_socket->bind(QHostAddress::LocalHost, kPort))
            connect(m_socket, &QUdpSocket::readyRead, this, &DetectionReceiver::_readPending);
        else
            qWarning() << "DetectionReceiver: cannot listen on port" << kPort << m_socket->errorString();
        m_timer.setInterval(250);
        connect(&m_timer, &QTimer::timeout, this, [this] { tick(QDateTime::currentMSecsSinceEpoch()); });
        m_timer.start();
    }
}

void DetectionReceiver::setEnabledStore(std::function<bool()> load, std::function<void(bool)> save)
{
    m_saveEnabled = std::move(save);
    if (load) {
        const bool on = load();
        if (on != m_enabled) {
            m_enabled = on;
            emit enabledChanged();
        }
    }
}

void DetectionReceiver::setEnabled(bool on)
{
    if (on == m_enabled)
        return;
    m_enabled = on;
    if (m_saveEnabled)
        m_saveEnabled(on);
    if (!on) {
        clearSelection();
        _clearObjects();
    }
    _event(QStringLiteral("detection_switch"), on ? QStringLiteral("on") : QStringLiteral("off"));
    emit enabledChanged();
}

void DetectionReceiver::_readPending()
{
    while (m_socket && m_socket->hasPendingDatagrams()) {
        const QNetworkDatagram d = m_socket->receiveDatagram();
        handleDatagram(d.data(), QDateTime::currentMSecsSinceEpoch());
    }
}

bool DetectionReceiver::handleDatagram(const QByteArray &data, qint64 nowMs)
{
    if (!m_enabled) {
        // Switched off: note that a detector is running, so the switch stays on screen, but show nothing
        m_lastMsgMs = nowMs;
        _setActive(true);
        return false;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject msg = doc.object();
    if (msg.value(QStringLiteral("v")).toInt() != 1)
        return false;
    const int w = msg.value(QStringLiteral("w")).toInt();
    const int h = msg.value(QStringLiteral("h")).toInt();
    if (w <= 0 || h <= 0)
        return false;

    // A restarted detector counts frames from 0 and reuses object IDs
    const qint64 frame = static_cast<qint64>(msg.value(QStringLiteral("frame")).toDouble());
    if (frame < m_lastFrame) {
        m_seenIds.clear();
        clearSelection();
    }
    m_lastFrame = frame;

    QVariantList list;
    bool selectedHere = false;
    for (const QJsonValue &v : msg.value(QStringLiteral("objects")).toArray()) {
        const QJsonObject o = v.toObject();
        const int id = o.value(QStringLiteral("id")).toInt();
        const double x = o.value(QStringLiteral("x")).toDouble(-1);
        const double y = o.value(QStringLiteral("y")).toDouble(-1);
        const double bw = o.value(QStringLiteral("bw")).toDouble();
        const double bh = o.value(QStringLiteral("bh")).toDouble();
        if (id <= 0 || x < 0 || y < 0 || bw <= 0 || bh <= 0 || x + bw > 1.01 || y + bh > 1.01)
            continue;
        const QString label = o.value(QStringLiteral("label")).toString();
        const double conf = o.value(QStringLiteral("conf")).toDouble();
        list.append(QVariantMap{
            {QStringLiteral("id"), id}, {QStringLiteral("label"), label}, {QStringLiteral("conf"), conf},
            {QStringLiteral("x"), x}, {QStringLiteral("y"), y}, {QStringLiteral("bw"), bw}, {QStringLiteral("bh"), bh}});
        if (id == m_selectedId)
            selectedHere = true;
        if (!m_seenIds.contains(id)) {
            m_seenIds.insert(id);
            if (m_newObjects.isEmpty())
                m_batchStartMs = nowMs;
            m_newObjects.append(QStringLiteral("%1 #%2").arg(label).arg(id));
        }
    }

    m_objects = list;
    m_frameW = w;
    m_frameH = h;
    m_fps = msg.value(QStringLiteral("fps")).toDouble();
    // Same computer, so the detector's clock is ours
    const qint64 t = static_cast<qint64>(msg.value(QStringLiteral("t")).toDouble());
    m_delayMs = t > 0 ? static_cast<int>(qBound(qint64(0), nowMs - t, qint64(60000))) : 0;
    m_lastMsgMs = nowMs;
    if (m_selectedId) {
        m_selectedInView = selectedHere;
        if (selectedHere)
            m_selectedSeenMs = nowMs;
    }
    _setActive(true);
    emit objectsChanged();
    if (!m_newObjects.isEmpty() && nowMs - m_batchStartMs >= kEventBatchMs)
        _flushNewObjects();
    return true;
}

void DetectionReceiver::tick(qint64 nowMs)
{
    if (!m_newObjects.isEmpty() && nowMs - m_batchStartMs >= kEventBatchMs)
        _flushNewObjects();
    if (m_active && nowMs - m_lastMsgMs > kStaleMs) {
        _clearObjects();
        _setActive(false);
        m_seenIds.clear(); // a restarted detector numbers its objects from 1 again
        _event(QStringLiteral("detection_stopped"), tr("no results from the detector for %1 s").arg(kStaleMs / 1000));
    }
    if (m_selectedId && nowMs - m_selectedSeenMs > kSelectionLostMs) {
        _event(QStringLiteral("detection_selection_lost"), QStringLiteral("%1 #%2").arg(m_selectedLabel).arg(m_selectedId));
        clearSelection();
    }
}

void DetectionReceiver::select(int id)
{
    for (const QVariant &v : std::as_const(m_objects)) {
        const QVariantMap o = v.toMap();
        if (o.value(QStringLiteral("id")).toInt() == id) {
            m_selectedId = id;
            m_selectedLabel = o.value(QStringLiteral("label")).toString();
            m_selectedInView = true;
            m_selectedSeenMs = m_lastMsgMs;
            _event(QStringLiteral("detection_selected"), QStringLiteral("%1 #%2").arg(m_selectedLabel).arg(id));
            emit selectedChanged();
            emit objectsChanged();
            return;
        }
    }
}

void DetectionReceiver::clearSelection()
{
    if (!m_selectedId)
        return;
    m_selectedId = 0;
    m_selectedLabel.clear();
    m_selectedInView = false;
    emit selectedChanged();
    emit objectsChanged();
}

void DetectionReceiver::_setActive(bool on)
{
    if (on == m_active)
        return;
    m_active = on;
    emit activeChanged();
}

void DetectionReceiver::_clearObjects()
{
    _flushNewObjects();
    if (m_objects.isEmpty())
        return;
    m_objects.clear();
    m_selectedInView = false;
    emit objectsChanged();
}

void DetectionReceiver::_flushNewObjects()
{
    if (m_newObjects.isEmpty())
        return;
    _event(QStringLiteral("detection"), m_newObjects.join(QStringLiteral(", ")));
    m_newObjects.clear();
}

void DetectionReceiver::_event(const QString &event, const QString &detail)
{
    if (m_eventSink)
        m_eventSink(event, detail);
}
