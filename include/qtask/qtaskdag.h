#ifndef QTASKDAG_H
#define QTASKDAG_H

/**
 * @file qtaskdag.h
 * @brief Дискретный граф асинхронных задач (DAG)
 * 
 * QTaskDAG позволяет описывать сложные зависимости между задачами с помощью
 * направленного ациклического графа (DAG). Задачи могут иметь зависимости,
 * и они будут выполнены в правильном порядке согласно топологическому сортировке.
 * 
 * @code
 * // Пример: задача3 зависит от task1 и task2
 * auto dag = QTaskDAG::create();
 * dag->add([]() -> QVariant { return task1(); }, "Task 1");
 * dag->add([]() -> QVariant { return task2(); }, "Task 2");
 * dag->add([]() -> QVariant { return task3(); }, "Task 3");
 * 
 * // task3 зависит от task1 и task2
 * dag->addDependency(3, 1);
 * dag->addDependency(3, 2);
 * 
 * dag->start();
 * auto results = dag->waitForAll();
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include "qfunctiontask.h"
#include "qslottask.h"
#include <QObject>
#include <QWaitCondition>
#include <vector>
#include <map>
#include <set>
#include <memory>
#include <functional>
#include <queue>
#include <QMutex>

/**
 * @brief Узел графа задач DAG
 * 
 * QTaskDAGNode представляет отдельную задачу в графе с идентификатором,
 * зависимостями и результатами выполнения.
 * 
 * @code
 * QTaskDAGNode node;
 * node.id = 1;
 * node.name = "Compute data";
 * node.weight = 2; // Важность для расчета прогресса
 * @endcode
 */
struct QTASK_EXPORT QTaskDAGNode
{
    int id = -1;                              ///< Уникальный идентификатор задачи
    std::shared_ptr<QTask> task;              ///< Указатель на выполняемую задачу
    std::vector<int> dependencies;            ///< Идентификаторы задач, от которых зависит этот узел
    std::vector<int> dependents;              ///< Идентификаторы задач, которые зависят от этого узла
    bool completed = false;                   ///< Является ли задача завершенной
    bool running = false;                     ///< Является ли задачаcurrently running
    bool failed = false;                      ///< Является ли задачей ошибочной
    QVariant result;                          ///< Результат выполнения задачи
    QString name;                             ///< Имя задачи (для отображения)
    int weight = 1;                           ///< Вес задачи для расчета прогресса

    /**
     * @brief Проверить, готова ли задача к выполнению
     * @return true Если задача не завершена, не running и не failed
     * @return false В противном случае
     * @note Задача готова, когда completed == false && running == false && failed == false
     */
    bool isReady() const {
        return !completed && !running && !failed;
    }
};

/**
 * @brief Дискретный граф асинхронных задач
 * 
 * QTaskDAG управляет выполнением задач с arbitrary зависимостями.
 * Задачи выполняются в топологическом порядке: задача начинается только тогда,
 * когда все ее зависимости完成了 (completed).
 * 
 * Поддерживает:
 * - Добавление задач через функции, слоты или существующие QTask объекты
 * - Определение зависимостей между задачами
 * - Веса задач для расчета общего прогресса
 * - Отмену всего графа одним вызовом
 * - Экспорт в формат DOT для визуализации
 * - Отслеживание прогресса каждого узла
 * 
 * @note Все задачи выполняются в отдельных потоках, управляемых внутренне QTask.
 * @warning Граф не должен содержать циклов (циклических зависимостей).
 * Используйте hasCycles() для проверки перед запуском.
 * @see hasCycles() for cycle detection
 * @see topologicalSort() for получение порядка выполнения
 */
class QTASK_EXPORT QTaskDAG : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskDAG)

public:
    using Ptr = std::shared_ptr<QTaskDAG>;
    using Func = std::function<QVariant()>;

    /**
     * @brief Создать пустой граф задач
     * @return std::shared_ptr<QTaskDAG> Пустой граф для добавления задач
     * @note Новый граф имеет начальный идентификатор 0 и пустой словарь узлов.
     * @warning Граф не начинает выполнение автоматически. Необходимо вызвать start().
     */
    static Ptr create() {
        return std::shared_ptr<QTaskDAG>(new QTaskDAG());
    }

    /**
     * @brief Добавить задачу из функции/лямбды с опциональным именем
     * @tparam Func Тип вызываемого объекта (лямбда, std::function)
     * @param func Функция QVariant() для выполнения
     * @param name Имя задачи (по умолчанию пустая строка)
     * @return int Уникальный идентификатор добавленной задачи
     * @note Идентификатор можно использовать для добавления зависимостей через addDependency().
     * @warning Идентификаторы уникальны в рамках одного экземпляра QTaskDAG.
     * @see addDependency() for установки зависимостей между任务
     */
    int add(Func func, const QString& name = QString()) {
        int id = m_nextId++;
        m_funcs[id] = func;
        m_nodes[id] = QTaskDAGNode();
        m_nodes[id].id = id;
        m_nodes[id].name = name;
        m_totalTasks++;
        return id;
    }

    /**
     * @brief Добавить задачу из слотного метода без аргументов
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода (указатель на член класса объекта QObject)
     * @param obj Указатель на объект
     * @param slot Указатель на метод сигнала-слота
     * @param name Имя задачи (по умолчанию пустая строка)
     * @return int Уникальный идентификатор добавленной задачи
     * @note Метод вызывается без аргументов. Результат упаковывается в QVariant.
     * @warning Объект obj должен жить пока задача выполняется в DAG.
     */
    template<typename T>
    int addSlot(T* obj, QVariant (T::*slot)(), const QString& name = QString()) {
        return add([obj, slot]() -> QVariant {
            return QVariant::fromValue((obj->*slot)());
        }, name);
    }

    /**
     * @brief Добавить существующую задачу QTask в граф
     * @param task Указатель на QTask для выполнения
     * @param name Имя задачи (по умолчанию пустая строка)
     * @return int Уникальный идентификатор добавленной задачи
     * @note Задача добавляется в граф с собственным идентификатором.
     * @warning Владение task остается у вызывающего. Задача должна быть корректно
     *          инициализирована и готова к выполнению при старте DAG.
     */
    int addTask(std::shared_ptr<QTask> task, const QString& name = QString()) {
        int id = m_nextId++;
        m_nodes[id] = QTaskDAGNode();
        m_nodes[id].id = id;
        m_nodes[id].task = task;
        m_nodes[id].name = name;
        m_totalTasks++;
        return id;
    }

    /**
     * @brief Добавить зависимость между задачами
     * @param taskId Идентификатор задачи, которая зависит (дочерняя)
     * @param dependencyId Идентификатор зависимости (родительская)
     * @return bool true Если зависимость успешно добавлена
     * @return false Если зависимость уже существует или невозможна (цикл и т.д.)
     * @note taskId будет ждать завершения dependencyId перед началом выполнения.
     * @warning Вызов addDependency(taskId, dependencyId) означает, что taskId ждет dependencyId.
     *          Неверный порядок может привести к ошибкам или непредвиденному поведению.
     * @see hasCycles() for проверки на циклы в графе
     */
    bool addDependency(int taskId, int dependencyId) {
        if (taskId == dependencyId) {
            return false; // Нельзя зависеть от самого себя
        }
        if (m_nodes.contains(taskId) && m_nodes.contains(dependencyId)) {
            m_nodes[taskId].dependencies.push_back(dependencyId);
            m_nodes[dependencyId].dependents.push_back(taskId);
            return true;
        }
        return false;
    }

    /**
     * @brief Добавить多个 зависимостей для одной задачи
     * @param taskId Идентификатор задачи, которая зависит
     * @param dependencyIds Вектор идентификаторов зависимостей
     * @return bool true Если все зависимости добавлены успешно
     * @return false Если любая зависимость не добавлена (задача или зависимость не существуют)
     * @note Эквивалентно многократному вызову addDependency() для каждого ID.
     * @see addDependency() for одиночного добавления зависимости
     */
    bool addDependencies(int taskId, const std::vector<int>& dependencyIds) {
        bool allAdded = true;
        for (int depId : dependencyIds) {
            if (!addDependency(taskId, depId)) {
                allAdded = false;
            }
        }
        return allAdded;
    }

    /**
     * @brief Установить вес задачи для расчета прогресса
     * @param taskId Идентификатор задачи
     * @param weight Новый вес (по умолчанию 1)
     * @return void
     * @note Вес влияет на расчет общего прогресса через progress().
     *       Задачи с большим весом имеют большее влияние на общий прогресс.
     * @warning taskId должен существовать в графе. Несуществующие ID игнорируются.
     */
    void setWeight(int taskId, int weight) {
        if (m_nodes.contains(taskId)) {
            m_nodes[taskId].weight = weight;
        }
    }

    /**
     * @brief Запустить выполнение всех задач в графе
     * @note Начинает асинхронное выполнение всех задач, чьи зависимости уже выполнены.
     *       Задачи запускаются в порядке топологической сортировки.
     * @warning После вызова start() задачи начинают выполняться. Не вызывайте addTask()
     *          после start() без перезапуска графа.
     * @see waitForAll() for блокирующее ожидание завершения
     * @see cancel() for отмены выполнения
     */
    void start();

    /**
     * @brief Блокировать выполнение до завершения всех задач
     * @return std::map<int, QVariant> Карта результатов, где ключ - идентификатор задачи,
     *         значение - QVariant результата выполнения
     * @throws std::runtime_error Если некоторые задачи были отменены с ошибкой
     * @note Блокирует текущий поток до сигнала finished() при выполнении всех задач.
     *       Результаты возвращаются по идентификаторам задач.
     * @warning Если некоторые задачи не были достижимы из-за невыполненных зависимостей,
     *          их результаты не будут включены в_map. Вызовите hasCycles() для диагностики.
     * @see progress() for отслеживание прогресса во время выполнения
     */
    std::map<int, QVariant> waitForAll();

    /**
     * @brief Отменить выполнение всего графа задач
     * @note Отменяет все running задачи и устанавливает флаг cancelled.
     *       Задачи, которые еще не начались, не будут запущены.
     * @warning После отмены некоторые задачи могут остаться в состоянии не-started.
     *          Используйте waitForAll() для ожидания завершения всех процессов.
     */
    void cancel();

    /**
     * @brief Проверить, завершена ли все задачи в графе
     * @return true Если все задачи завершены (успешно, с ошибкой или отменены)
     * @return false Если остаются незавершенные running задачи
     * @note Функция потокобезопасна (noexcept)
     */
    bool isFinished() const;

    /**
     * @brief Получить количество задач в графе
     * @return size_t Общее количество добавленных задач
     * @note Включает в себя как завершенные, так и запущенные/незапущенные задачи.
     */
    size_t count() const;

    /**
     * @brief Получить количество завершенных задач
     * @return size_t Количество задач с completed == true
     * @note Функция потокобезопасна (noexcept)
     */
    size_t completedCount() const;

    /**
     * @brief Получить текущий прогресс выполнения графа (0-100)
     * @return int Значение прогресса от 0 до 100
     * @note Рассчитывается на основе завершенного веса по сравнению с общим весом всех задач.
     * @note Функция потокобезопасна (noexcept)
     * @see QTaskDAGNode::weight для настройки веса отдельной задачи
     */
    int progress() const;

    /**
     * @brief Получить узел графа по его идентификатору
     * @param id Идентификатор задачи
     * @return std::optional<QTaskDAGNode> Узел задачи или пустой optional если ID не существует
     * @note Позволяет осмотреть состояние задачи (результат, статус completion и т.д.)
     * @warning Если ID не существует в графе, возвращается пустой optional.
     * @see QTaskDAGNode для структуры данных узла
     */
    std::optional<QTaskDAGNode> getNode(int id) const {
        if (m_nodes.contains(id)) {
            return m_nodes.at(id);
        }
        return std::nullopt;
    }

    /**
     * @brief Получить все узлы графа
     * @return std::map<int, QTaskDAGNode> Карта всех задач с их текущим состоянием
     * @note Возвращает копию текущего состояния всех задач в графе.
     * @warning Результат может быть устаревшим сразу после получения при параллельном выполнении.
     */
    std::map<int, QTaskDAGNode> getAllNodes() const;

    /**
     * @brief Проверить наличие циклов в графе зависимостей
     * @return true Если в графе обнаручены циклы (невозможно выполнить топологическую сортировку)
     * @return false Если граф ациклический (корректен для выполнения)
     * @note Вызывайте перед start() для обеспечения корректности выполнения.
     * @warning Запуск графа с циклами может привести к deadlockу или бесконечному ожиданию.
     * @note Использует алгоритм DFS для обнаруждения циклов.
     * @example
     * if (dag->hasCycles()) {
     *     qDebug() << "Graph has cycles, fixing dependencies...";
     * }
     */
    bool hasCycles() const;

    /**
     * @brief Получить топологическую сортировку задач
     * @return std::vector<int> Вектор идентификаторов задач в порядке выполнения
     * @return пустой вектор Если в графе есть циклы (hasCycles() вернет true)
     * @note Задачи должны выполняться в этом порядке для корректной зависимости.
     * @warning Результат актуален на момент вызова. При добавлении новых зависимостей
     *          после вызова результат может измениться.
     * @example
     * auto order = dag->topologicalSort();
     * for (int id : order) {
     *     qDebug() << "Execute task" << id;
     * }
     */
    std::vector<int> topologicalSort() const;

    /**
     * @brief Экспорт графа в формат DOT (Graphviz)
     * @return QString Строка в формате DOT для визуализации графа
     * @note Может быть использован с Graphviz или другими инструментами для построения диаграмм.
     * @warning Сгенерированная строка может быть большой для больших графов.
     * @see hasCycles() for проверки на корректность перед визуализацией
     */
    QString exportToDot() const;

signals:
    /**
     * @brief Сигнал emitted когда начинается выполнение задачи с определенным ID
     * @param id Идентификатор задачи, начавшей выполнение
     * @param name Название задачи (из QTaskDAGNode)
     * @note Излучается из рабочего потока при старте каждой задачи
     */
    void nodeStarted(int id, const QString& name);

    /**
     * @brief Сигнал emitted когда задача завершена с результатом
     * @param id Идентификатор завершенной задачи
     * @param name Название задачи
     * @param result Результат выполнения QVariant
     * @note Излущается после завершения каждой задачи
     */
    void nodeCompleted(int id, const QString& name, const QVariant& result);

    /**
     * @brief Сигнал emitted когда задача завершилась с ошибкой
     * @param id Идентификатор задачи с ошибкой
     * @param name Название задачи
     * @param error Сообщение об ошибке
     * @note Излущается когда в run() происходит exception или setError()
     */
    void nodeFailed(int id, const QString& name, const QString& error);

    /**
     * @brief Сигнал emission прогресса графа в целом
     * @param percent Прогресс в процентах (0-100)
     * @note Излучается периодически во время выполнения для отслеживания общего прогресса
     */
    void progressUpdated(int percent);

    /**
     * @brief Сигнал emitted при критической ошибке DAG
     * @param message QString с описанием ошибки
     * @note Излучается при непоправимых ситуациях (например, циклические зависимости при старте)
     */
    void dagError(const QString& message);

private:
    QTaskDAG() = default;

    class DAGTask;
    void executeNext();
    void onTaskFinished(int id, const QVariant& result);
    void onTaskError(int id, const QString& error);
    void onTaskCancelled(int id);
    std::vector<int> getReadyNodes() const;
    void updateProgress();
    void checkFinished();

    std::map<int, QTaskDAGNode> m_nodes;                  ///< Узлы графа с данными задач
    std::map<int, Func> m_funcs;                          ///< Хранение функций по ID (для задач без QTask)
    std::map<int, std::shared_ptr<QTask>> m_activeTasks; ///< Активные (running) задачи по ID
    std::set<int> m_completedNodes;                       ///< Множество завершенных ID задач
    int m_nextId = 0;                                     ///< Следующий доступный ID
    int m_totalTasks = 0;                                 ///< Общее количество задач
    int m_completedCount = 0;                             ///< Счетчик завершенных задач
    bool m_finished = false;                              ///< Флаг завершения всего графа
    bool m_cancelled = false;                             ///< Флаг отмены графа
    QString m_error;                                      ///< Последнее ошибка графа
    int m_currentProgress = 0;                            ///< Текущий прогресс в процентах

    mutable QMutex m_mutex;                               ///< Мьютекс для потокобезопасности
    QWaitCondition m_condition;                           ///< Условная переменная для ожидания задач
};

#endif // QTASKDAG_H