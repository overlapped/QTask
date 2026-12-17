#include <qtask/qtaskdag.h>
#include <QEventLoop>
#include <QDebug>
#include <algorithm>

class QTaskDAG::DAGTask : public QTask
{
public:
    DAGTask(Func func, QTaskDAG* parent, int id)
        : m_func(func)
        , m_parent(parent)
        , m_id(id)
    {
    }
    
    ~DAGTask() = default;  // Публичный деструктор
    
protected:
    QVariant run() override {
        if (shouldCancel()) {
            return QVariant();
        }
        
        try {
            return m_func();
        } catch (const std::exception& e) {
            setError(QString::fromUtf8(e.what()));
            return QVariant();
        } catch (...) {
            setError("Unknown exception");
            return QVariant();
        }
    }
    
    void onCancel() override {
        if (m_parent) {
            m_parent->onTaskCancelled(m_id);
        }
    }
    
private:
    Func m_func;
    QTaskDAG* m_parent;
    int m_id;
};

QTaskDAG::Ptr QTaskDAG::create() {
    return Ptr(new QTaskDAG());
}

int QTaskDAG::add(Func func, const QString& name) {
    int id = m_nextId++;

    QTaskDAGNode node;
    node.id = id;
    node.task = nullptr;
    node.name = name.isEmpty() ? QString("task_%1").arg(id) : name;
    node.completed = false;
    node.running = false;
    node.failed = false;
    node.weight = 1;

    m_nodes[id] = node;
    m_funcs[id] = func;                                     // Сохраняем функцию
    m_totalTasks++;

    return id;
  }

void QTaskDAG::executeNext() {
    if (m_cancelled || m_finished) {
        return;
      }

    auto readyNodes = getReadyNodes();

    for (int nodeId : readyNodes) {
        auto& node = m_nodes[nodeId];
        node.running = true;

        // Берём функцию из сохранённых
        auto it = m_funcs.find(nodeId);
        if (it == m_funcs.end()) {
            qWarning() << "QTaskDAG: No function for node" << nodeId;
            continue;
          }

        auto task = std::make_shared<DAGTask>(it->second, this, nodeId);

        m_activeTasks[nodeId] = task;
        emit nodeStarted(nodeId, node.name);

        QObject::connect(task.get(), static_cast<void(QTask::*)(const QVariant&)>(&QTask::finished),
            [this, nodeId](const QVariant& result) {
                onTaskFinished(nodeId, result);
              });

        QObject::connect(task.get(), &QTask::taskError,
            [this, nodeId](const QString& error) {
                onTaskError(nodeId, error);
              });

        task->start();
      }
  }

bool QTaskDAG::hasCycles() const {
    std::set<int> visited;
    std::set<int> recursionStack;

    std::function<bool(int)> dfs = [&](int nodeId) -> bool {
        visited.insert(nodeId);
        recursionStack.insert(nodeId);

        auto it = m_nodes.find(nodeId);
        if (it != m_nodes.end()) {
            for (int depId : it->second.dependencies) {
                if (recursionStack.find(depId) != recursionStack.end()) {
                    return true;
                  }
                if (visited.find(depId) == visited.end()) {
                    if (dfs(depId)) {
                        return true;
                      }
                  }
              }
          }

        recursionStack.erase(nodeId);
        return false;
      };

    for (const auto& pair : m_nodes) {
        if (visited.find(pair.first) == visited.end()) {
            if (dfs(pair.first)) {
                return true;
              }
          }
      }

    return false;
  }

int QTaskDAG::addTask(std::shared_ptr<QTask> task, const QString& name) {
    return add([task]() -> QVariant {
        return task->waitForResult();
    }, name);
}

bool QTaskDAG::addDependency(int taskId, int dependencyId) {
    if (m_nodes.find(taskId) == m_nodes.end() ||
        m_nodes.find(dependencyId) == m_nodes.end()) {
        return false;
    }
    
    m_nodes[taskId].dependencies.push_back(dependencyId);
    m_nodes[dependencyId].dependents.push_back(taskId);
    
    if (hasCycles()) {
        m_nodes[taskId].dependencies.pop_back();
        m_nodes[dependencyId].dependents.pop_back();
        return false;
    }
    
    return true;
}

bool QTaskDAG::addDependencies(int taskId, const std::vector<int>& dependencyIds) {
    for (int depId : dependencyIds) {
        if (!addDependency(taskId, depId)) {
            return false;
        }
    }
    return true;
}

void QTaskDAG::setWeight(int taskId, int weight) {
    if (m_nodes.find(taskId) != m_nodes.end()) {
        m_nodes[taskId].weight = weight;
    }
}

void QTaskDAG::start() {
    if (m_nodes.empty()) {
        qWarning() << "QTaskDAG: No tasks to execute";
        return;
    }
    
    if (hasCycles()) {
        qWarning() << "QTaskDAG: Graph has cycles!";
        return;
    }
    
    m_finished = false;
    m_cancelled = false;
    m_completedCount = 0;
    m_currentProgress = 0;
    m_completedNodes.clear();
    m_error.clear();
    
    for (auto& pair : m_nodes) {
        pair.second.completed = false;
        pair.second.running = false;
        pair.second.failed = false;
    }
    
    executeNext();
}

std::map<int, QVariant> QTaskDAG::waitForAll() {
    if (!m_finished) {
        QEventLoop loop;
        QObject::connect(this, &QTaskDAG::finished, &loop, &QEventLoop::quit);
        loop.exec();
    }
    
    std::map<int, QVariant> results;
    for (const auto& pair : m_nodes) {
        results[pair.first] = pair.second.result;
    }
    return results;
}

void QTaskDAG::cancel() {
    if (m_finished || m_cancelled) {
        return;
    }
    
    m_cancelled = true;
    
    for (auto& pair : m_activeTasks) {
        if (pair.second) {
            pair.second->cancel();
        }
    }
    m_activeTasks.clear();
    
    m_finished = true;
}

bool QTaskDAG::isFinished() const {
    return m_finished;
}

size_t QTaskDAG::count() const {
    return m_nodes.size();
}

size_t QTaskDAG::completedCount() const {
    return m_completedCount;
}

int QTaskDAG::progress() const {
    return m_currentProgress;
}

std::optional<QTaskDAGNode> QTaskDAG::getNode(int id) const {
    auto it = m_nodes.find(id);
    if (it != m_nodes.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::map<int, QTaskDAGNode> QTaskDAG::getAllNodes() const {
    return m_nodes;
}

std::vector<int> QTaskDAG::topologicalSort() const {
    std::map<int, int> inDegree;
    std::queue<int> queue;
    std::vector<int> result;
    
    for (const auto& pair : m_nodes) {
        inDegree[pair.first] = static_cast<int>(pair.second.dependencies.size());
        if (inDegree[pair.first] == 0) {
            queue.push(pair.first);
        }
    }
    
    while (!queue.empty()) {
        int nodeId = queue.front();
        queue.pop();
        result.push_back(nodeId);
        
        auto it = m_nodes.find(nodeId);
        if (it != m_nodes.end()) {
            for (int depId : it->second.dependents) {
                inDegree[depId]--;
                if (inDegree[depId] == 0) {
                    queue.push(depId);
                }
            }
        }
    }
    
    return result;
}

QString QTaskDAG::exportToDot() const {
    QString dot = "digraph QTaskDAG {\n";
    dot += "  rankdir=LR;\n";
    dot += "  node [shape=box];\n\n";
    
    for (const auto& pair : m_nodes) {
        const auto& node = pair.second;
        QString color = node.completed ? "green" : 
                       node.running ? "orange" :
                       node.failed ? "red" : "white";
        dot += QString("  node_%1 [label=\"%2\\n(%3)\", style=filled, fillcolor=%4];\n")
            .arg(node.id)
            .arg(node.name)
            .arg(node.id)
            .arg(color);
    }
    
    dot += "\n";
    for (const auto& pair : m_nodes) {
        for (int depId : pair.second.dependencies) {
            dot += QString("  node_%1 -> node_%2;\n")
                .arg(depId)
                .arg(pair.first);
        }
    }
    
    dot += "}\n";
    return dot;
}

void QTaskDAG::onTaskFinished(int id, const QVariant& result) {
    auto it = m_nodes.find(id);
    if (it == m_nodes.end()) {
        return;
    }
    
    auto& node = it->second;
    node.completed = true;
    node.running = false;
    node.result = result;
    
    m_completedNodes.insert(id);
    m_completedCount++;
    m_activeTasks.erase(id);
    
    emit nodeCompleted(id, node.name, result);
    updateProgress();
    
    if (m_completedCount == m_totalTasks) {
        m_finished = true;
        emit finished();
    } else {
        executeNext();
    }
}

void QTaskDAG::onTaskError(int id, const QString& error) {
    auto it = m_nodes.find(id);
    if (it == m_nodes.end()) {
        return;
    }
    
    auto& node = it->second;
    node.failed = true;
    node.running = false;
    node.completed = true;
    m_completedNodes.insert(id);
    m_completedCount++;
    m_activeTasks.erase(id);
    m_error = error;
    
    emit nodeFailed(id, node.name, error);
    emit dagError(error);
    
    updateProgress();
    
    if (m_completedCount == m_totalTasks) {
        m_finished = true;
        emit finished();
    } else {
        executeNext();
    }
}

void QTaskDAG::onTaskCancelled(int id) {
    auto it = m_nodes.find(id);
    if (it == m_nodes.end()) {
        return;
    }
    
    auto& node = it->second;
    node.running = false;
    node.completed = true;
    m_completedNodes.insert(id);
    m_activeTasks.erase(id);
    
    if (!m_cancelled) {
        m_cancelled = true;
        m_finished = true;
    }
}

std::vector<int> QTaskDAG::getReadyNodes() const {
    std::vector<int> ready;
    
    for (const auto& pair : m_nodes) {
        const auto& node = pair.second;
        if (!node.isReady()) {
            continue;
        }
        
        bool allDepsCompleted = true;
        for (int depId : node.dependencies) {
            auto it = m_nodes.find(depId);
            if (it == m_nodes.end() || !it->second.completed) {
                allDepsCompleted = false;
                break;
            }
        }
        
        if (allDepsCompleted) {
            ready.push_back(pair.first);
        }
    }
    
    std::sort(ready.begin(), ready.end(),
              [this](int a, int b) {
                  return m_nodes.at(a).weight > m_nodes.at(b).weight;
              });
    
    return ready;
}

void QTaskDAG::updateProgress() {
    if (m_totalTasks == 0) {
        m_currentProgress = 0;
        return;
    }
    int newProgress = (m_completedCount * 100) / m_totalTasks;
    if (newProgress != m_currentProgress) {
        m_currentProgress = newProgress;
        emit progressUpdated(m_currentProgress);
    }
}

void QTaskDAG::checkFinished() {
    // Не используется
}
