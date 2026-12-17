#include <qtask/qtaskgroup.h>
#include <QEventLoop>
#include <QDebug>

QTaskGroup::Ptr QTaskGroup::create() {
    return Ptr(new QTaskGroup());
}

QTaskGroup* QTaskGroup::addTask(std::shared_ptr<QTask> task) {
    TaskInfo info;
    info.task = task;
    info.index = static_cast<int>(m_tasks.size());
    info.completed = false;
    info.hasError = false;
    
    m_tasks.push_back(info);
    m_totalTasks = static_cast<int>(m_tasks.size());
    
    return this;
}

void QTaskGroup::start() {
    if (m_tasks.empty()) {
        qWarning() << "QTaskGroup: No tasks to start";
        return;
    }
    
    m_finished = false;
    m_cancelled = false;
    m_completedCount = 0;
    m_error.clear();
    
    // Запускаем все задачи
    for (size_t i = 0; i < m_tasks.size(); ++i) {
        auto& info = m_tasks[i];
        auto task = info.task;
        
        if (!task) {
            continue;
        }
        
        int index = info.index;
        
        // Подключаем сигналы (убираем taskStarted - его нет в QTask)
        QObject::connect(task.get(), static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
                         [this, index](const QVariant& result) {
            onTaskFinished(index, result);
        });
        
        QObject::connect(task.get(), &QTask::taskError,
                         [this, index](const QString& error) {
            onTaskError(index, error);
        });
        
        QObject::connect(task.get(), &QTask::cancelled,
                         [this, index]() {
            onTaskCancelled(index);
        });
        
        // Запускаем задачу
        task->start();
    }
}

std::vector<QVariant> QTaskGroup::waitForAll() {
    if (m_tasks.empty()) {
        return std::vector<QVariant>();
    }
    
    if (!m_finished) {
        QEventLoop loop;
        // Используем правильные сигнатуры
        QObject::connect(this, static_cast<void(QTaskGroup::*)()>(&QTaskGroup::allFinished), 
                         &loop, &QEventLoop::quit);
        QObject::connect(this, &QTaskGroup::cancelled, 
                         &loop, &QEventLoop::quit);
        QObject::connect(this, &QTaskGroup::taskError, 
                         &loop, &QEventLoop::quit);
        loop.exec();
    }
    
    if (m_cancelled) {
        throw std::runtime_error("Task group cancelled");
    }
    
    if (!m_error.isEmpty()) {
        throw std::runtime_error(m_error.toStdString());
    }
    
    std::vector<QVariant> results;
    results.reserve(m_tasks.size());
    
    for (auto& info : m_tasks) {
        results.push_back(info.result);
    }
    
    return results;
}

QVariant QTaskGroup::waitForAny() {
    if (m_tasks.empty()) {
        return QVariant();
    }
    
    // Проверяем, есть ли уже завершённые задачи
    {
        QMutexLocker locker(&m_mutex);
        for (auto& info : m_tasks) {
            if (info.completed) {
                return info.result;
            }
        }
    }
    
    if (!m_finished) {
        QEventLoop loop;
        QObject::connect(this, &QTaskGroup::anyFinished, &loop, &QEventLoop::quit);
        QObject::connect(this, &QTaskGroup::cancelled, &loop, &QEventLoop::quit);
        QObject::connect(this, &QTaskGroup::taskError, &loop, &QEventLoop::quit);
        loop.exec();
    }
    
    if (m_cancelled) {
        throw std::runtime_error("Task group cancelled");
    }
    
    if (!m_error.isEmpty()) {
        throw std::runtime_error(m_error.toStdString());
    }
    
    // Находим первую завершённую задачу
    QMutexLocker locker(&m_mutex);
    for (auto& info : m_tasks) {
        if (info.completed) {
            return info.result;
        }
    }
    
    return QVariant();
}

void QTaskGroup::cancel() {
    if (m_finished || m_cancelled) {
        return;
    }
    
    m_cancelled = true;
    
    // Отменяем все задачи
    for (auto& info : m_tasks) {
        if (info.task && !info.completed) {
            info.task->cancel();
        }
    }
    
    m_finished = true;
    emit cancelled();
}

bool QTaskGroup::isFinished() const {
    return m_finished;
}

bool QTaskGroup::isCancelled() const {
    return m_cancelled;
}

size_t QTaskGroup::count() const {
    return m_tasks.size();
}

size_t QTaskGroup::completedCount() const {
    return m_completedCount;
}

int QTaskGroup::progress() const {
    if (m_totalTasks == 0) return 0;
    if (m_finished) return 100;
    return (m_completedCount * 100) / m_totalTasks;
}

QString QTaskGroup::error() const {
    return m_error;
}

void QTaskGroup::onTaskStarted(int index) {
    // Сигнал taskStarted отсутствует, этот метод не вызывается
}

void QTaskGroup::onTaskFinished(int index, const QVariant& result) {
    {
        QMutexLocker locker(&m_mutex);
        if (index >= 0 && index < static_cast<int>(m_tasks.size())) {
            m_tasks[index].result = result;
            m_tasks[index].completed = true;
        }
        m_completedCount++;
    }
    
    // Убираем taskCompleted сигнал - его нет в определении
    // emit taskCompleted(m_completedCount, m_totalTasks);
    emit progress((m_completedCount * 100) / m_totalTasks);
    
    checkAnyFinished(index);
    checkAllFinished();
}

void QTaskGroup::onTaskError(int index, const QString& error) {
    m_error = error;
    m_finished = true;
    m_cancelled = true;
    emit taskError(error);
}

void QTaskGroup::onTaskCancelled(int index) {
    {
        QMutexLocker locker(&m_mutex);
        if (index >= 0 && index < static_cast<int>(m_tasks.size())) {
            m_tasks[index].completed = true;
        }
    }
    
    if (!m_cancelled) {
        m_cancelled = true;
        m_finished = true;
        emit cancelled();
    }
}

void QTaskGroup::checkAllFinished() {
    bool allDone = true;
    {
        QMutexLocker locker(&m_mutex);
        for (auto& info : m_tasks) {
            if (!info.completed) {
                allDone = false;
                break;
            }
        }
    }
    
    if (allDone && !m_finished) {
        m_finished = true;
        
        std::vector<QVariant> results;
        results.reserve(m_tasks.size());
        for (auto& info : m_tasks) {
            results.push_back(info.result);
        }
        
        emit allFinished();
        emit allFinished(results);
    }
}

void QTaskGroup::checkAnyFinished(int index) {
    bool anyDone = false;
    QVariant result;
    
    {
        QMutexLocker locker(&m_mutex);
        if (index >= 0 && index < static_cast<int>(m_tasks.size())) {
            if (m_tasks[index].completed) {
                anyDone = true;
                result = m_tasks[index].result;
            }
        }
    }
    
    if (anyDone) {
        emit anyFinished(result);
    }
}
