#include <qtask/qtasktimer.h>
#include <QDebug>

QTaskTimer::Ptr QTaskTimer::create(int intervalMs) {
    return Ptr(new QTaskTimer(intervalMs));
}

QTaskTimer::QTaskTimer(int intervalMs)
    : QObject(nullptr)
    , m_intervalMs(intervalMs)
{
    if (m_intervalMs < 1) {
        m_intervalMs = 1;
    }
    
    m_timer.setInterval(m_intervalMs);
    m_timer.setSingleShot(false);
    
    QObject::connect(&m_timer, &QTimer::timeout, this, &QTaskTimer::onTimeout);
}

QTaskTimer* QTaskTimer::withInterval(int intervalMs) {
    if (intervalMs < 1) intervalMs = 1;
    m_intervalMs = intervalMs;
    m_timer.setInterval(m_intervalMs);
    return this;
}

QTaskTimer* QTaskTimer::withRepeatCount(int count) {
    m_repeatCount = count;
    m_remainingRepeats = count;
    return this;
}

QTaskTimer* QTaskTimer::singleShot() {
    m_singleShot = true;
    m_timer.setSingleShot(true);
    return this;
}

QTaskTimer* QTaskTimer::withStartDelay(int delayMs) {
    m_startDelayMs = delayMs;
    return this;
}

QTaskTimer* QTaskTimer::withErrorHandler(ErrorHandler handler) {
    m_errorHandler = handler;
    return this;
}

QTaskTimer* QTaskTimer::add(Func func) {
    m_tasks.push_back(func);
    return this;
}

QTaskTimer* QTaskTimer::addTask(std::shared_ptr<QTask> task) {
    return add([task]() -> QVariant {
        return task->waitForResult();
    });
}

void QTaskTimer::start() {
    if (m_tasks.empty()) {
        qWarning() << "QTaskTimer: No tasks to execute";
        return;
    }
    
    if (m_running) {
        return;
    }
    
    m_running = true;
    m_paused = false;
    m_executionCount = 0;
    m_remainingRepeats = m_repeatCount;
    
    if (m_startDelayMs > 0) {
        QTimer::singleShot(m_startDelayMs, [this]() {
            if (m_running && !m_paused) {
                m_timer.start();
                emit started();
            }
        });
    } else {
        m_timer.start();
        emit started();
    }
}

void QTaskTimer::stop() {
    if (!m_running) {
        return;
    }
    
    m_running = false;
    m_paused = false;
    m_timer.stop();
    
    if (m_currentTask) {
        m_currentTask->cancel();
        m_currentTask.reset();
    }
    
    emit stopped();
    emit finished();
}

void QTaskTimer::pause() {
    if (!m_running || m_paused) {
        return;
    }
    
    m_paused = true;
    m_timer.stop();
    
    if (m_currentTask) {
        m_currentTask->cancel();
        m_currentTask.reset();
    }
    
    emit paused();
}

void QTaskTimer::resume() {
    if (!m_running || !m_paused) {
        return;
    }
    
    m_paused = false;
    
    if (!m_tasks.empty()) {
        m_timer.start();
        emit resumed();
    }
}

bool QTaskTimer::isActive() const {
    return m_running && !m_paused && m_timer.isActive();
}

bool QTaskTimer::isPaused() const {
    return m_paused;
}

int QTaskTimer::interval() const {
    return m_intervalMs;
}

int QTaskTimer::executionCount() const {
    return m_executionCount;
}

void QTaskTimer::clear() {
    m_tasks.clear();
    if (m_currentTask) {
        m_currentTask->cancel();
        m_currentTask.reset();
    }
}

void QTaskTimer::onTimeout() {
    if (m_tasks.empty() || !m_running || m_paused) {
        return;
    }
    
    if (m_remainingRepeats == 0) {
        stop();
        return;
    }
    
    // Увеличиваем счётчик выполнения
    m_executionCount++;
    
    // Выполняем все задачи в таймере
    for (auto& func : m_tasks) {
        try {
            auto task = QFunctionTask::create(func);
            m_currentTask = task;
            
            QObject::connect(task.get(), static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
                             [this](const QVariant& result) {
                onTaskFinished(result);
            });
            
            QObject::connect(task.get(), &QTask::taskError,
                             [this](const QString& error) {
                onTaskError(error);
            });
            
            task->start();
            QVariant result = task->waitForResult();
            onTaskFinished(result);
            
        } catch (const std::exception& e) {
            QString error = QString("Exception: %1").arg(e.what());
            onTaskError(error);
        } catch (...) {
            onTaskError("Unknown exception");
        }
    }
    
    // Уменьшаем оставшиеся повторения
    if (m_remainingRepeats > 0) {
        m_remainingRepeats--;
    }
    
    // Если таймер одноразовый или достигнут лимит
    if (m_singleShot || m_remainingRepeats == 0) {
        stop();
    }
}

void QTaskTimer::onTaskFinished(const QVariant& result) {
    emit executed(m_executionCount, result);
}

void QTaskTimer::onTaskError(const QString& error) {
    if (m_errorHandler) {
        m_errorHandler(error, m_executionCount);
    }
    emit timerError(error, m_executionCount);
}
