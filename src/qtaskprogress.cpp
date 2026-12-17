#include <qtask/qtaskprogress.h>
#include <QEventLoop>
#include <QDebug>

QTaskProgress::Ptr QTaskProgress::create() {
    return Ptr(new QTaskProgress());
}

std::shared_ptr<QTask> QTaskProgress::add(Func func, int weight) {
    auto task = QFunctionTask::create(func);
    return addChild(task, weight);
}

std::shared_ptr<QTask> QTaskProgress::addChild(std::shared_ptr<QTask> task, int weight) {
    TaskInfo info;
    info.task = task;
    info.weight = qBound(0, weight, 100);
    info.index = static_cast<int>(m_tasks.size());
    info.completed = false;
    
    m_tasks.push_back(info);
    m_totalWeight += info.weight;
    
    // Подключаем сигналы
    QObject::connect(task.get(), static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
                     [this, index = info.index](const QVariant& result) {
        onTaskCompleted(index, result);
    });
    
    QObject::connect(task.get(), &QTask::taskError,
                     [this](const QString& error) {
        onTaskError(error);
    });
    
    return task;
}

std::shared_ptr<QTaskProgress> QTaskProgress::addSubProgress(int weight) {
    auto sub = QTaskProgress::create();
    
    TaskInfo info;
    info.subProgress = sub;
    info.weight = qBound(0, weight, 100);
    info.index = static_cast<int>(m_tasks.size());
    info.completed = false;
    
    m_tasks.push_back(info);
    m_totalWeight += info.weight;
    
    QObject::connect(sub.get(), &QTaskProgress::progressUpdated,
                     [this](int percent) {
        onSubProgressUpdated(percent);
    });
    
    QObject::connect(sub.get(), &QTaskProgress::allFinished,
                     [this]() {
        // Находим и отмечаем соответствующую задачу
        for (auto& info : m_tasks) {
            if (info.subProgress && info.subProgress->isFinished() && !info.completed) {
                info.completed = true;
                m_completedWeight += info.weight;
                updateProgress();
                checkAllFinished();
                break;
            }
        }
    });
    
    return sub;
}

void QTaskProgress::start() {
    m_finished = false;
    m_cancelled = false;
    m_completedWeight = 0;
    m_currentProgress = 0;
    
    for (auto& info : m_tasks) {
        if (info.task) {
            info.task->start();
        } else if (info.subProgress) {
            info.subProgress->start();
        }
    }
}

std::vector<QVariant> QTaskProgress::waitForAll() {
    if (!m_finished) {
        QEventLoop loop;
        QObject::connect(this, &QTaskProgress::allFinished, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return std::vector<QVariant>(); // TODO: собрать результаты
}

void QTaskProgress::cancel() {
    m_cancelled = true;
    for (auto& info : m_tasks) {
        if (info.task) {
            info.task->cancel();
        } else if (info.subProgress) {
            info.subProgress->cancel();
        }
    }
}

int QTaskProgress::progress() const {
    return m_currentProgress;
}

size_t QTaskProgress::count() const {
    return m_tasks.size();
}

size_t QTaskProgress::completedCount() const {
    size_t count = 0;
    for (const auto& info : m_tasks) {
        if (info.completed) count++;
    }
    return count;
}

bool QTaskProgress::isFinished() const {
    return m_finished;
}

void QTaskProgress::onTaskCompleted(int index, const QVariant& result) {
    if (index >= 0 && index < static_cast<int>(m_tasks.size())) {
        m_tasks[index].completed = true;
        m_tasks[index].result = result;
        m_completedWeight += m_tasks[index].weight;
        emit taskCompleted(index, m_tasks[index].weight);
        updateProgress();
        checkAllFinished();
    }
}

void QTaskProgress::onTaskError(const QString& error) {
    qDebug() << "QTaskProgress: Ошибка:" << error;
}

void QTaskProgress::onSubProgressUpdated(int percent) {
    // Пересчитываем общий прогресс
    updateProgress();
}

void QTaskProgress::updateProgress() {
    if (m_totalWeight == 0) {
        m_currentProgress = 0;
        return;
    }
    
    int newProgress = (m_completedWeight * 100) / m_totalWeight;
    
    // Добавляем прогресс от подзадач
    for (const auto& info : m_tasks) {
        if (info.subProgress && !info.completed) {
            int subWeight = (info.weight * 100) / m_totalWeight;
            int subProgress = (info.subProgress->progress() * subWeight) / 100;
            newProgress += subProgress;
        }
    }
    
    m_currentProgress = qBound(0, newProgress, 100);
    emit progressUpdated(m_currentProgress);
}

void QTaskProgress::checkAllFinished() {
    bool allDone = true;
    for (const auto& info : m_tasks) {
        if (!info.completed) {
            allDone = false;
            break;
        }
    }
    
    if (allDone) {
        m_finished = true;
        m_currentProgress = 100;
        emit progressUpdated(100);
        emit allFinished();
    }
}
