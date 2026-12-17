#include <qtask/qtaskpriority.h>
#include <QEventLoop>
#include <QDebug>

// ============== QPriorityTask ==============

QPriorityTask::Ptr QPriorityTask::create(Func func, QTaskPriority priority) {
    return Ptr(new QPriorityTask(func, priority));
}

QPriorityTask::QPriorityTask(Func func, QTaskPriority priority)
    : m_func(func)
    , m_priority(priority)
{
}

QVariant QPriorityTask::run() {
    if (m_cancelled) {
        setError("Task cancelled");
        return QVariant();
    }
    return m_func();
}

QTaskPriority QPriorityTask::priority() const {
    return m_priority;
}

void QPriorityTask::setPriority(QTaskPriority priority) {
    m_priority = priority;
}

bool QPriorityTask::isPriorityTask() const {
    return true;
}

// ============== QPriorityScheduler ==============

QPriorityScheduler::Ptr QPriorityScheduler::create() {
    return Ptr(new QPriorityScheduler());
}

int QPriorityScheduler::add(Func func, QTaskPriority priority, const QString& name) {
    int id = m_nextId++;
    
    PriorityTask task;
    task.id = id;
    task.priority = static_cast<int>(priority);
    task.func = func;
    task.name = name.isEmpty() ? QString("task_%1").arg(id) : name;
    
    QMutexLocker locker(&m_mutex);
    m_queue.push(task);
    m_taskInfo[id] = task;
    m_totalTasks++;
    
    return id;
}

int QPriorityScheduler::addTask(std::shared_ptr<QTask> task, 
                                 QTaskPriority priority, 
                                 const QString& name) {
    return add([task]() -> QVariant {
        return task->waitForResult();
    }, priority, name);
}

void QPriorityScheduler::start() {
    m_finished = false;
    m_cancelled = false;
    m_activeCount = 0;
    m_completedTasks = 0;
    m_totalTasks = static_cast<int>(m_queue.size());
    m_results.clear();
    m_results.reserve(m_totalTasks);
    m_error.clear();
    
    scheduleNext();
}

std::vector<QVariant> QPriorityScheduler::waitForAll() {
    if (!m_finished) {
        QEventLoop loop;
        QObject::connect(this, &QPriorityScheduler::finished, &loop, &QEventLoop::quit);
        loop.exec();
    }
    
    if (m_cancelled) {
        throw std::runtime_error("Priority scheduler cancelled");
    }
    
    if (!m_error.isEmpty()) {
        throw std::runtime_error(m_error.toStdString());
    }
    
    return m_results;
}

void QPriorityScheduler::cancel() {
    if (m_finished || m_cancelled) {
        return;
    }
    
    m_cancelled = true;
    
    for (auto& pair : m_activeTasks) {
        if (pair.second) {
            pair.second->cancel();
        }
    }
    
    QMutexLocker locker(&m_mutex);
    while (!m_queue.empty()) {
        m_queue.pop();
    }
    m_taskInfo.clear();
    
    m_finished = true;
    emit cancelled();
}

bool QPriorityScheduler::isFinished() const {
    return m_finished;
}

size_t QPriorityScheduler::queueSize() const {
    QMutexLocker locker(&m_mutex);
    return m_queue.size();
}

size_t QPriorityScheduler::activeCount() const {
    return m_activeCount;
}

void QPriorityScheduler::clear() {
    QMutexLocker locker(&m_mutex);
    while (!m_queue.empty()) {
        m_queue.pop();
    }
    m_taskInfo.clear();
}

void QPriorityScheduler::scheduleNext() {
    if (m_cancelled || m_finished) {
        return;
    }
    
    while (true) {
        PriorityTask task;
        bool hasTask = false;
        
        {
            QMutexLocker locker(&m_mutex);
            if (!m_queue.empty()) {
                task = m_queue.top();
                m_queue.pop();
                hasTask = true;
            }
        }
        
        if (!hasTask) {
            if (m_activeCount == 0 && !m_finished) {
                m_finished = true;
                emit finished();
            }
            break;
        }
        
        auto qtask = QPriorityTask::create(task.func, 
                                          static_cast<QTaskPriority>(task.priority));
        
        {
            QMutexLocker locker(&m_mutex);
            m_activeTasks[task.id] = qtask;
        }
        
        m_activeCount++;
        emit taskStarted(task.id, task.name);
        
        QObject::connect(qtask.get(), static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
                         [this, id = task.id](const QVariant& result) {
            onTaskFinished(id, result);
        });
        
        QObject::connect(qtask.get(), &QTask::taskError,
                         [this, id = task.id](const QString& errorMsg) {
            onTaskError(id, errorMsg);
        });
        
        QObject::connect(qtask.get(), &QTask::cancelled,
                         [this, id = task.id]() {
            onTaskCancelled(id);
        });
        
        qtask->start();
    }
}

void QPriorityScheduler::onTaskFinished(int id, const QVariant& result) {
    {
        QMutexLocker locker(&m_mutex);
        m_results.push_back(result);
        m_completedTasks++;
        m_activeTasks.erase(id);
        
        auto it = m_taskInfo.find(id);
        if (it != m_taskInfo.end()) {
            emit taskCompleted(id, it->second.name, result);
        }
    }
    
    m_activeCount--;
    emit progress((m_completedTasks * 100) / m_totalTasks);
    
    scheduleNext();
}

void QPriorityScheduler::onTaskError(int id, const QString& errorMsg) {
    m_error = errorMsg;
    m_finished = true;
    m_cancelled = true;
    emit schedulerError(errorMsg);
}

void QPriorityScheduler::onTaskCancelled(int id) {
    {
        QMutexLocker locker(&m_mutex);
        m_activeTasks.erase(id);
        auto it = m_taskInfo.find(id);
        if (it != m_taskInfo.end()) {
            emit taskCompleted(id, it->second.name, QVariant());
        }
    }
    
    m_activeCount--;
    
    if (!m_cancelled) {
        m_cancelled = true;
        m_finished = true;
    }
    
    scheduleNext();
}
