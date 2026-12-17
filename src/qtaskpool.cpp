#include <qtask/qtaskpool.h>
#include <QEventLoop>
#include <QDebug>
#include <QTimer>

QTaskPool::Ptr QTaskPool::create(int maxConcurrent) {
    return Ptr(new QTaskPool(maxConcurrent));
}

QTaskPool::QTaskPool(int maxConcurrent)
    : QObject(nullptr)
    , m_maxConcurrent(maxConcurrent)
{
    if (m_maxConcurrent < 1) {
        m_maxConcurrent = 1;
    }
}

QTaskPool* QTaskPool::addTask(std::shared_ptr<QTask> task) {
    m_queue.push([task]() -> QVariant {
        return task->waitForResult();
    });
    if (m_started) {
        scheduleNext();
    }
    return this;
}

void QTaskPool::start() {
    if (m_started) {
        return;
    }
    
    if (m_queue.empty() && m_priorityQueue.empty()) {
        qWarning() << "QTaskPool: No tasks to execute";
        return;
    }
    
    m_started = true;
    m_finished = false;
    m_cancelled = false;
    m_completedCount = 0;
    m_totalCount = static_cast<int>(m_queue.size() + m_priorityQueue.size());
    m_results.clear();
    m_results.reserve(m_totalCount);
    m_error.clear();
    
    QTimer::singleShot(0, this, [this]() {
        scheduleNext();
    });
}

std::vector<QVariant> QTaskPool::waitForAll() {
    if (!m_started) {
        start();
    }
    
    if (m_finished || m_cancelled) {
        if (m_cancelled) {
            throw std::runtime_error("Task pool cancelled");
        }
        if (!m_error.isEmpty()) {
            throw std::runtime_error(m_error.toStdString());
        }
        return m_results;
    }
    
    QEventLoop loop;
    QObject::connect(this, &QTaskPool::finished, &loop, &QEventLoop::quit);
    QObject::connect(this, &QTaskPool::cancelled, &loop, &QEventLoop::quit);
    QObject::connect(this, &QTaskPool::taskError, &loop, &QEventLoop::quit);
    loop.exec();
    
    if (m_cancelled) {
        throw std::runtime_error("Task pool cancelled");
    }
    
    if (!m_error.isEmpty()) {
        throw std::runtime_error(m_error.toStdString());
    }
    
    return m_results;
}

void QTaskPool::cancel() {
    if (m_finished || m_cancelled) {
        return;
    }
    
    qDebug() << "QTaskPool: Cancelling pool...";
    m_cancelled = true;
    m_started = true;
    
    // Отменяем выполняющиеся задачи
    {
        QMutexLocker locker(&m_mutex);
        for (auto& task : m_activeTasks) {
            if (task && !task->isFinished()) {
                task->cancel();
            }
        }
        m_activeTasks.clear();
        m_activeCount = 0;
    }
    
    // Очищаем очередь
    while (!m_queue.empty()) {
        m_queue.pop();
    }
    while (!m_priorityQueue.empty()) {
        m_priorityQueue.pop();
    }
    
    m_finished = true;
    emit cancelled();
    emit finished();
}

bool QTaskPool::isFinished() const {
    return m_finished;
}

bool QTaskPool::isCancelled() const {
    return m_cancelled;
}

int QTaskPool::progress() const {
    if (m_totalCount == 0) return 0;
    if (m_finished) return 100;
    return (m_completedCount * 100) / m_totalCount;
}

size_t QTaskPool::queueSize() const {
    return m_queue.size() + m_priorityQueue.size();
}

size_t QTaskPool::activeCount() const {
    return m_activeCount;
}

int QTaskPool::maxConcurrent() const {
    return m_maxConcurrent;
}

void QTaskPool::setMaxConcurrent(int max) {
    if (max < 1) max = 1;
    m_maxConcurrent = max;
    if (m_started && !m_finished) {
        scheduleNext();
    }
}

void QTaskPool::clearQueue() {
    while (!m_queue.empty()) {
        m_queue.pop();
    }
    while (!m_priorityQueue.empty()) {
        m_priorityQueue.pop();
    }
}

void QTaskPool::scheduleNext() {
    if (m_cancelled || m_finished) {
        return;
    }
    
    while (m_activeCount < m_maxConcurrent) {
        std::function<QVariant()> func;
        
        if (!m_priorityQueue.empty()) {
            auto task = m_priorityQueue.top();
            m_priorityQueue.pop();
            func = task.func;
            m_usePriorityQueue = true;
        } else if (!m_queue.empty()) {
            func = m_queue.front();
            m_queue.pop();
        } else {
            break;
        }
        
        if (!func) {
            continue;
        }
        
        auto taskPtr = QFunctionTask::create(func);
        QTask* task = taskPtr.get();
        
        {
            QMutexLocker locker(&m_mutex);
            m_activeTasks.push_back(taskPtr);
            m_activeCount++;
        }
        
        int index = m_completedCount + m_activeCount;
        emit taskStarted(index);
        
        QObject::connect(task, static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
                         [this](const QVariant& result) {
            onTaskFinished(result);
        });
        
        QObject::connect(task, &QTask::taskError,
                         [this](const QString& errorMsg) {
            onTaskError(errorMsg);
        });
        
        QObject::connect(task, &QTask::cancelled,
                         [this]() {
            onTaskCancelled();
        });
        
        task->start();
    }
}

void QTaskPool::onTaskFinished(const QVariant& result) {
    addResult(result);
    
    {
        QMutexLocker locker(&m_mutex);
        m_completedCount++;
        m_activeCount--;
        if (m_activeCount < 0) m_activeCount = 0;
        
        for (auto it = m_activeTasks.begin(); it != m_activeTasks.end(); ++it) {
            if (*it && (*it)->isFinished()) {
                m_activeTasks.erase(it);
                break;
            }
        }
    }
    
    if (m_totalCount > 0) {
        emit taskCompleted(m_completedCount, m_totalCount);
        emit progress((m_completedCount * 100) / m_totalCount);
    }
    
    if (isAllFinished()) {
        m_finished = true;
        emit finished();
        emit allFinished(m_results);
    } else {
        scheduleNext();
    }
}

void QTaskPool::onTaskError(const QString& errorMsg) {
    m_error = errorMsg;
    m_finished = true;
    m_cancelled = true;
    m_started = true;
    emit taskError(errorMsg);
    emit finished();
}

void QTaskPool::onTaskCancelled() {
    {
        QMutexLocker locker(&m_mutex);
        m_activeCount--;
        if (m_activeCount < 0) m_activeCount = 0;
    }
    
    if (!m_cancelled) {
        m_cancelled = true;
        m_finished = true;
        emit cancelled();
        emit finished();
    }
}

void QTaskPool::addResult(const QVariant& result) {
    QMutexLocker locker(&m_mutex);
    m_results.push_back(result);
}

bool QTaskPool::isAllFinished() const {
    return m_finished || (m_activeCount == 0 && queueSize() == 0 && m_completedCount == m_totalCount);
}
