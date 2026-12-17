#include <qtask/qtasktimeout.h>
#include <QEventLoop>
#include <QDebug>
#include <QTimer>
#include <QMetaObject>

/**
 * @brief Внутренняя задача с таймаутом
 */
class QTaskTimeout::TimeoutTask : public QTask
{
public:
    TimeoutTask(Func func, QTaskTimeout* parent)
        : m_func(func)
        , m_parent(parent)
    {
    }
    
protected:
    QVariant run() override {
        if (shouldCancel()) {
            qDebug() << "TimeoutTask: Отменено!";
            return QVariant();
        }
        
        try {
            return m_func();
        } catch (const std::exception& e) {
            setError(QString("Exception: %1").arg(e.what()));
            return QVariant();
        } catch (...) {
            setError("Unknown exception");
            return QVariant();
        }
    }
    
private:
    Func m_func;
    QTaskTimeout* m_parent;
};

QTaskTimeout::Ptr QTaskTimeout::create(int timeoutMs) {
    return Ptr(new QTaskTimeout(timeoutMs));
}

QTaskTimeout::QTaskTimeout(int timeoutMs)
    : QObject(nullptr)
    , m_timeoutMs(timeoutMs)
{
    if (m_timeoutMs < 1) {
        m_timeoutMs = 1;
    }
    qDebug() << "QTaskTimeout: создан с таймаутом" << m_timeoutMs << "мс";
}

QTaskTimeout* QTaskTimeout::withTimeout(int timeoutMs) {
    if (timeoutMs < 1) timeoutMs = 1;
    m_timeoutMs = timeoutMs;
    qDebug() << "QTaskTimeout: withTimeout установлен" << m_timeoutMs << "мс";
    return this;
}

QTaskTimeout* QTaskTimeout::withErrorHandler(ErrorHandler handler) {
    m_errorHandler = handler;
    return this;
}

QTaskTimeout* QTaskTimeout::withCancelHandler(CancelHandler handler) {
    m_cancelHandler = handler;
    return this;
}

QTaskTimeout* QTaskTimeout::withAutoCancel(bool autoCancel) {
    m_autoCancel = autoCancel;
    return this;
}

std::shared_ptr<QTask> QTaskTimeout::execute(Func func) {
    auto task = std::make_shared<TimeoutTask>(func, this);
    m_task = task;
    m_timedOut = false;
    m_taskFinished = false;
    m_timerStarted = false;
    
    qDebug() << "QTaskTimeout: execute, таймаут =" << m_timeoutMs << "мс";
    
    // Подключаем сигналы задачи
    QObject::connect(task.get(), static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
                     [this](const QVariant&) {
        onTaskSuccess();
    });
    
    QObject::connect(task.get(), &QTask::taskError,
                     [this](const QString& error) {
        onTaskError(error);
    });
    
    QObject::connect(task.get(), &QTask::cancelled,
                     [this]() {
        onTaskCancelled();
    });
    
    return task;
}

void QTaskTimeout::startTimeoutTimer() {
    if (m_timedOut || m_taskFinished || m_timerStarted) {
        qDebug() << "QTaskTimeout: startTimeoutTimer - уже запущено или завершено";
        return;
    }
    
    m_timerStarted = true;
    qDebug() << "QTaskTimeout: Запуск таймаута на" << m_timeoutMs << "мс";
    
    // Используем обычный QTimer, который будет жить в этом объекте
    auto timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(m_timeoutMs);
    
    connect(timer, &QTimer::timeout, this, [this, timer]() {
        qDebug() << "QTaskTimeout: Таймер сработал через" << m_timeoutMs << "мс";
        timer->deleteLater();
        onTimeout();
    });
    
    timer->start();
}

void QTaskTimeout::onTimeout() {
    qDebug() << "QTaskTimeout: onTimeout - timedOut=" << m_timedOut 
             << ", taskFinished=" << m_taskFinished;
    
    if (m_timedOut || m_taskFinished) {
        qDebug() << "QTaskTimeout: onTimeout - уже завершено, пропуск";
        return;
    }
    
    if (!m_task) {
        qDebug() << "QTaskTimeout: onTimeout - нет задачи, пропуск";
        return;
    }
    
    qDebug() << "QTaskTimeout: ТАЙМАУТ! Задача не завершилась за" << m_timeoutMs << "мс";
    m_timedOut = true;
    emit timedOut();
    
    if (m_errorHandler) {
        m_errorHandler(QString("Task timeout after %1 ms").arg(m_timeoutMs));
    }
    
    if (m_autoCancel) {
        qDebug() << "QTaskTimeout: Отмена задачи по таймауту";
        m_task->cancel();
    }
}

void QTaskTimeout::onTaskSuccess() {
    qDebug() << "QTaskTimeout: onTaskSuccess (задача завершена успешно)";
    m_taskFinished = true;
    if (!m_timedOut) {
        emit timeoutError(QString());
    }
}

void QTaskTimeout::onTaskError(const QString& error) {
    qDebug() << "QTaskTimeout: onTaskError:" << error;
    m_taskFinished = true;
    if (m_errorHandler && !m_timedOut) {
        m_errorHandler(error);
    }
    emit timeoutError(error);
}

void QTaskTimeout::onTaskCancelled() {
    qDebug() << "QTaskTimeout: onTaskCancelled";
    m_taskFinished = true;
    if (m_cancelHandler) {
        m_cancelHandler();
    }
    emit cancelled();
}
