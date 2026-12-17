#include <qtask/qtaskmetrics.h>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QDebug>
#include <QUuid>

// ============== QTaskMetricsData ==============

QString QTaskMetricsData::toString() const {
    return QString("Task %1 [%2]: %3 ms, success=%4, attempts=%5")
        .arg(taskId)
        .arg(taskType)
        .arg(executionTime)
        .arg(success)
        .arg(attempts);
}

// ============== QTaskMetrics::Statistics ==============

QString QTaskMetrics::Statistics::toString() const {
    return QString(
        "Statistics:\n"
        "  Total tasks: %1\n"
        "  Successful: %2\n"
        "  Failed: %3\n"
        "  Cancelled: %4\n"
        "  Total time: %5 ms\n"
        "  Average time: %6 ms\n"
        "  Min time: %7 ms\n"
        "  Max time: %8 ms\n"
        "  Total attempts: %9\n"
        "  Success rate: %10%"
    )
    .arg(totalTasks)
    .arg(successfulTasks)
    .arg(failedTasks)
    .arg(cancelledTasks)
    .arg(totalExecutionTime)
    .arg(averageTime, 0, 'f', 2)
    .arg(minTime, 0, 'f', 2)
    .arg(maxTime, 0, 'f', 2)
    .arg(totalAttempts)
    .arg(successRate * 100, 0, 'f', 2);
}

// ============== MetricsTask ==============

class QTaskMetrics::MetricsTask : public QTask
{
public:
    MetricsTask(Func func, QTaskMetrics* parent, const QString& taskId)
        : m_func(func)
        , m_parent(parent)
        , m_taskId(taskId.isEmpty() ? QUuid::createUuid().toString() : taskId)
    {
        m_timer.start();
        m_threadId = QString::number(reinterpret_cast<quintptr>(QThread::currentThreadId()));
    }
    
    ~MetricsTask() {
        if (m_parent && m_parent->isEnabled()) {
            m_endTime = QDateTime::currentMSecsSinceEpoch();
            m_executionTime = m_timer.elapsed();
            
            QTaskMetricsData data;
            data.taskId = m_taskId;
            data.taskType = "QTask";
            data.startTime = m_startTime;
            data.endTime = m_endTime;
            data.executionTime = m_executionTime;
            data.success = m_success;
            data.cancelled = m_cancelled;
            data.attempts = 1;
            data.error = m_error;
            data.threadId = m_threadId;
            data.result = m_result;
            data.progressPeak = m_progressPeak;
            data.progressSteps = m_progressSteps;
            
            m_parent->onTaskFinished(data);
        }
    }
    
protected:
    QVariant run() override {
        if (!m_parent || !m_parent->isEnabled()) {
            return m_func();
        }
        
        m_startTime = QDateTime::currentMSecsSinceEpoch();
        emit m_parent->taskStarted(m_taskId);
        
        try {
            QVariant result = m_func();
            m_success = true;
            m_result = result;
            return result;
        } catch (const std::exception& e) {
            m_error = QString::fromUtf8(e.what());
            m_success = false;
            setError(m_error);
            return QVariant();
        } catch (...) {
            m_error = "Unknown exception";
            m_success = false;
            setError(m_error);
            return QVariant();
        }
    }
    
    void onCancel() override {
        m_cancelled = true;
        m_success = false;
    }
    
    void setProgress(int percent) {
        QTask::setProgress(percent);
        if (percent > m_progressPeak) {
            m_progressPeak = percent;
        }
        m_progressSteps++;
    }
    
private:
    Func m_func;
    QTaskMetrics* m_parent;
    QString m_taskId;
    QElapsedTimer m_timer;
    qint64 m_startTime = 0;
    qint64 m_endTime = 0;
    qint64 m_executionTime = 0;
    bool m_success = false;
    bool m_cancelled = false;
    QString m_error;
    QString m_threadId;
    QVariant m_result;
    int m_progressPeak = 0;
    int m_progressSteps = 0;
};

// ============== QTaskMetrics ==============

QTaskMetrics::Ptr QTaskMetrics::create() {
    return Ptr(new QTaskMetrics());
}

std::shared_ptr<QTask> QTaskMetrics::wrap(Func func, const QString& taskId) {
    return std::make_shared<MetricsTask>(func, this, taskId);
}

std::shared_ptr<QTask> QTaskMetrics::wrapTask(std::shared_ptr<QTask> task, const QString& taskId) {
    return wrap([task]() -> QVariant {
        return task->waitForResult();
    }, taskId);
}

std::vector<QTaskMetricsData> QTaskMetrics::getAllMetrics() const {
    QMutexLocker locker(&m_mutex);
    return m_metrics;
}

std::optional<QTaskMetricsData> QTaskMetrics::getMetric(const QString& taskId) const {
    QMutexLocker locker(&m_mutex);
    for (const auto& metric : m_metrics) {
        if (metric.taskId == taskId) {
            return metric;
        }
    }
    return std::nullopt;
}

QTaskMetrics::Statistics QTaskMetrics::statistics() const {
    QMutexLocker locker(&m_mutex);
    Statistics stats;
    
    if (m_metrics.empty()) {
        return stats;
    }
    
    stats.totalTasks = static_cast<int>(m_metrics.size());
    stats.minTime = std::numeric_limits<double>::max();
    stats.maxTime = 0;
    
    for (const auto& metric : m_metrics) {
        if (metric.success) {
            stats.successfulTasks++;
        } else if (metric.cancelled) {
            stats.cancelledTasks++;
        } else {
            stats.failedTasks++;
        }
        
        stats.totalExecutionTime += metric.executionTime;
        stats.totalAttempts += metric.attempts;
        
        double time = static_cast<double>(metric.executionTime);
        if (time < stats.minTime) stats.minTime = time;
        if (time > stats.maxTime) stats.maxTime = time;
    }
    
    stats.averageTime = static_cast<double>(stats.totalExecutionTime) / stats.totalTasks;
    stats.successRate = static_cast<double>(stats.successfulTasks) / stats.totalTasks;
    
    return stats;
}

QTaskMetrics::Statistics QTaskMetrics::statisticsByType(const QString& taskType) const {
    QMutexLocker locker(&m_mutex);
    Statistics stats;
    
    auto it = m_metricsByType.find(taskType);
    if (it == m_metricsByType.end()) {
        return stats;
    }
    
    stats.minTime = std::numeric_limits<double>::max();
    stats.maxTime = 0;
    
    for (const auto& metric : it->second) {
        stats.totalTasks++;
        if (metric.success) {
            stats.successfulTasks++;
        } else if (metric.cancelled) {
            stats.cancelledTasks++;
        } else {
            stats.failedTasks++;
        }
        stats.totalExecutionTime += metric.executionTime;
        stats.totalAttempts += metric.attempts;
        
        double time = static_cast<double>(metric.executionTime);
        if (time < stats.minTime) stats.minTime = time;
        if (time > stats.maxTime) stats.maxTime = time;
    }
    
    stats.averageTime = static_cast<double>(stats.totalExecutionTime) / stats.totalTasks;
    stats.successRate = static_cast<double>(stats.successfulTasks) / stats.totalTasks;
    
    return stats;
}

void QTaskMetrics::clear() {
    QMutexLocker locker(&m_mutex);
    m_metrics.clear();
    m_metricsByType.clear();
}

QString QTaskMetrics::exportToJson() const {
    QMutexLocker locker(&m_mutex);
    
    QJsonArray array;
    for (const auto& metric : m_metrics) {
        QJsonObject obj;
        obj["taskId"] = metric.taskId;
        obj["taskType"] = metric.taskType;
        obj["startTime"] = static_cast<qint64>(metric.startTime);
        obj["endTime"] = static_cast<qint64>(metric.endTime);
        obj["executionTime"] = static_cast<qint64>(metric.executionTime);
        obj["success"] = metric.success;
        obj["cancelled"] = metric.cancelled;
        obj["attempts"] = metric.attempts;
        obj["error"] = metric.error;
        obj["threadId"] = metric.threadId;
        obj["progressPeak"] = metric.progressPeak;
        obj["progressSteps"] = metric.progressSteps;
        array.append(obj);
    }
    
    QJsonDocument doc(array);
    return QString::fromUtf8(doc.toJson(QJsonDocument::Indented));
}

bool QTaskMetrics::importFromJson(const QString& json) {
    QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray()) {
        return false;
    }
    
    QMutexLocker locker(&m_mutex);
    m_metrics.clear();
    m_metricsByType.clear();
    
    QJsonArray array = doc.array();
    for (const auto& item : array) {
        QJsonObject obj = item.toObject();
        QTaskMetricsData metric;
        metric.taskId = obj["taskId"].toString();
        metric.taskType = obj["taskType"].toString();
        metric.startTime = obj["startTime"].toInteger();
        metric.endTime = obj["endTime"].toInteger();
        metric.executionTime = obj["executionTime"].toInteger();
        metric.success = obj["success"].toBool();
        metric.cancelled = obj["cancelled"].toBool();
        metric.attempts = obj["attempts"].toInt();
        metric.error = obj["error"].toString();
        metric.threadId = obj["threadId"].toString();
        metric.progressPeak = obj["progressPeak"].toInt();
        metric.progressSteps = obj["progressSteps"].toInt();
        m_metrics.push_back(metric);
        m_metricsByType[metric.taskType].push_back(metric);
    }
    
    return true;
}

void QTaskMetrics::setEnabled(bool enabled) {
    m_enabled = enabled;
}

bool QTaskMetrics::isEnabled() const {
    return m_enabled;
}

void QTaskMetrics::onTaskFinished(const QTaskMetricsData& data) {
    QMutexLocker locker(&m_mutex);
    m_metrics.push_back(data);
    m_metricsByType[data.taskType].push_back(data);
    emit taskFinished(data);
}
