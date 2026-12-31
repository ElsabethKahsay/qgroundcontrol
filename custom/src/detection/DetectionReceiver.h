#pragma once

#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <functional>

class QUdpSocket;

// Takes the detector's results (tools/detector/detector.py, one JSON datagram
// per frame on localhost) and gives QML the boxes to draw. Logs new objects
// and the pilot's selection in Events. Shows nothing and costs nothing when no
// detector is running.
class DetectionReceiver : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(QVariantList objects READ objects NOTIFY objectsChanged)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY objectsChanged)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY objectsChanged)
    Q_PROPERTY(double fps READ fps NOTIFY objectsChanged)
    Q_PROPERTY(int delayMs READ delayMs NOTIFY objectsChanged)
    Q_PROPERTY(int selectedId READ selectedId NOTIFY selectedChanged)
    Q_PROPERTY(QString selectedLabel READ selectedLabel NOTIFY selectedChanged)
    Q_PROPERTY(bool selectedInView READ selectedInView NOTIFY objectsChanged)

public:
    static constexpr quint16 kPort = 5700;
    static constexpr qint64 kStaleMs = 1000;        // no message this long: detector gone
    static constexpr qint64 kSelectionLostMs = 3000; // selected object out of view this long: let go
    static constexpr qint64 kEventBatchMs = 2000;    // new objects are logged together

    explicit DetectionReceiver(QObject *parent = nullptr, bool listen = true);

    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    bool active() const { return m_active; }
    QVariantList objects() const { return m_objects; }
    int frameWidth() const { return m_frameW; }
    int frameHeight() const { return m_frameH; }
    double fps() const { return m_fps; }
    int delayMs() const { return m_delayMs; }
    int selectedId() const { return m_selectedId; }
    QString selectedLabel() const { return m_selectedLabel; }
    bool selectedInView() const { return m_selectedInView; }

    Q_INVOKABLE void select(int id);
    Q_INVOKABLE void clearSelection();

    void setEventSink(std::function<void(const QString &, const QString &)> sink) { m_eventSink = std::move(sink); }
    void setEnabledStore(std::function<bool()> load, std::function<void(bool)> save);

    // Public for the tests: one datagram, and the periodic check, at a given time
    bool handleDatagram(const QByteArray &data, qint64 nowMs);
    void tick(qint64 nowMs);

signals:
    void enabledChanged();
    void activeChanged();
    void objectsChanged();
    void selectedChanged();

private:
    void _readPending();
    void _setActive(bool on);
    void _clearObjects();
    void _flushNewObjects();
    void _event(const QString &event, const QString &detail);

    QUdpSocket *m_socket = nullptr;
    QTimer m_timer;
    bool m_enabled = true;
    bool m_active = false;
    QVariantList m_objects;
    int m_frameW = 0;
    int m_frameH = 0;
    double m_fps = 0.0;
    int m_delayMs = 0;
    qint64 m_lastMsgMs = 0;
    qint64 m_lastFrame = -1;

    int m_selectedId = 0;
    QString m_selectedLabel;
    bool m_selectedInView = false;
    qint64 m_selectedSeenMs = 0;

    QSet<int> m_seenIds;
    QStringList m_newObjects;
    qint64 m_batchStartMs = 0;

    std::function<void(const QString &, const QString &)> m_eventSink;
    std::function<void(bool)> m_saveEnabled;
};
