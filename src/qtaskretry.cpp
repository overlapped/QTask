#include <qtask/qtaskretry.h>
#include <QThread>
#include <QDebug>
#include <QElapsedTimer>

/**
 * @brief Внутренняя задача для Retry
 */
class QTaskRetry::RetryTask : public QTask
{
public:
    RetryTask(QTaskRetry* parent, Func func)
        : m_parent(parent)
        , m_func(func)
        , m_attempt(0)
    {
    }
    
protected:
    QVariant run() override {
        if (shouldCancel()) {
            qDebug() << "RetryTask: Отменено!";
            return QVariant();
        }
        
        int maxAttempts = m_parent->m_maxAttempts;
        int delayMs = m_parent->m_delayMs;
        double backoff = m_parent->m_backoff;
        int maxDelayMs = m_parent->m_maxDelayMs;
        bool logging = m_parent->m_logging;
        
        QVariant result;
        QString lastError;
        
        for (int attempt = 0; attempt < maxAttempts; ++attempt) {
            m_attempt = attempt + 1;
            
            if (logging) {
                qDebug() << "RetryTask: Попытка" << m_attempt << "из" << maxAttempts;
            }
            
            try {
                result = m_func();
                
                // Проверяем условие для повторной попытки
                if (m_parent->m_condition && m_parent->m_condition(result)) {
                    lastError = "Condition failed";
                    if (logging) {
                        qDebug() << "RetryTask: Условие не выполнено, повторная попытка";
                    }
                    
                    if (attempt < maxAttempts - 1) {
                        emit m_parent->attemptFailed(m_attempt, lastError);
                        waitForRetry(attempt, maxAttempts);
                        continue;
                    }
                }
                
                // Успешно
                emit m_parent->attemptSucceeded(result);
                if (logging) {
                    qDebug() << "RetryTask: Успешно на попытке" << m_attempt;
                }
                return result;
                
            } catch (const std::exception& e) {
                lastError = QString::fromUtf8(e.what());
                if (logging) {
                    qDebug() << "RetryTask: Ошибка на попытке" << m_attempt << ":" << lastError;
                }
                
                if (m_parent->m_errorHandler) {
                    m_parent->m_errorHandler(lastError, m_attempt);
                }
                
                emit m_parent->attemptFailed(m_attempt, lastError);
                
                if (attempt < maxAttempts - 1) {
                    waitForRetry(attempt, maxAttempts);
                }
            } catch (...) {
                lastError = "Unknown exception";
                if (logging) {
                    qDebug() << "RetryTask: Неизвестная ошибка на попытке" << m_attempt;
                }
                
                emit m_parent->attemptFailed(m_attempt, lastError);
                
                if (attempt < maxAttempts - 1) {
                    waitForRetry(attempt, maxAttempts);
                }
            }
        }
        
        // Все попытки провалились
        emit m_parent->allAttemptsFailed(lastError);
        setError("All attempts failed: " + lastError);
        return QVariant();
    }
    
private:
    void waitForRetry(int attempt, int maxAttempts) {
        // Вычисляем задержку с учётом backoff
        int currentDelay = m_parent->m_delayMs;
        for (int i = 0; i < attempt; ++i) {
            currentDelay = static_cast<int>(currentDelay * m_parent->m_backoff);
        }
        if (currentDelay > m_parent->m_maxDelayMs) {
            currentDelay = m_parent->m_maxDelayMs;
        }
        
        if (attempt < maxAttempts - 1) {
            emit m_parent->attemptRetrying(m_attempt + 1, currentDelay);
        }
        
        if (m_parent->m_logging) {
            qDebug() << "RetryTask: Ожидание" << currentDelay << "мс перед попыткой" << (m_attempt + 1);
        }
        
        // Ожидаем с возможностью отмены
        for (int i = 0; i < currentDelay; i += 10) {
            if (shouldCancel()) {
                return;
            }
            QThread::msleep(10);
        }
    }
    
private:
    QTaskRetry* m_parent;
    Func m_func;
    int m_attempt;
};

// Реализация QTaskRetry

QTaskRetry::Ptr QTaskRetry::create() {
    return Ptr(new QTaskRetry());
}

QTaskRetry* QTaskRetry::withMaxAttempts(int attempts) {
    if (attempts < 1) attempts = 1;
    m_maxAttempts = attempts;
    return this;
}

QTaskRetry* QTaskRetry::withDelay(int delayMs) {
    if (delayMs < 0) delayMs = 0;
    m_delayMs = delayMs;
    return this;
}

QTaskRetry* QTaskRetry::withBackoff(double backoff) {
    if (backoff < 1.0) backoff = 1.0;
    m_backoff = backoff;
    return this;
}

QTaskRetry* QTaskRetry::withMaxDelay(int maxDelayMs) {
    if (maxDelayMs < 0) maxDelayMs = 0;
    m_maxDelayMs = maxDelayMs;
    return this;
}

QTaskRetry* QTaskRetry::withCondition(Condition condition) {
    m_condition = condition;
    return this;
}

QTaskRetry* QTaskRetry::withErrorHandler(ErrorHandler handler) {
    m_errorHandler = handler;
    return this;
}

QTaskRetry* QTaskRetry::withLogging(bool enabled) {
    m_logging = enabled;
    return this;
}

std::shared_ptr<QTask> QTaskRetry::execute(Func func) {
    auto task = std::make_shared<RetryTask>(this, func);
    return task;
}
