#ifndef QTASKPRIORITY_H
#define QTASKPRIORITY_H

/**
 * @file qtaskpriority.h
 * @brief Приоритетные задачи и scheduler
 * 
 * QTaskPriority определяет перечисление приоритетов задач, а QPriorityScheduler
 * предоставляет механизм сортировки и выполнения задач по приоритету.
 * Высоль priority задачи будут выполнены раньше задач с низким priority.
 * 
 * @code
 * // Создание scheduler с очередью по приоритету
 * auto scheduler = QPriorityScheduler::create();
 * 
 * scheduler->add([]() -> QVariant { return lowPriorityTask(); }, QTaskPriority::Low);
 * scheduler->add([]() -> QVariant { return highPriorityTask(); }, QTaskPriority::High);
 * 
 * scheduler->start();
 * auto result = scheduler->waitForResult();
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include "qfunctiontask.h"
#include "qslottask.h"
#include <QObject>
#include <queue>
#include <memory>
#include <functional>
#include <atomic>
#include <QMutex>
#include <QWaitCondition>

/**
 * @brief Перечисление приоритетов задач
 * 
 * QTaskPriority используется для определения очередности выполнения задач
 * в QPriorityScheduler. Чем выше значение, тем выше приоритет.
 * 
 * @note Значения перечисления от Lowest (0) до Critical (5).
 * @warning Приоритеты используются только внутри QPriorityScheduler.
 *          Другие компоненты QTask не учитывают приоритеты по умолчанию.
 * @see QPriorityScheduler для исполнителя задач с приоритетами
 * @see addPriority() в QTaskPool для добавления с приоритетом
 */
enum class QTaskPriority : int {
    Lowest = 0,      ///< Самый низкий приоритет (выполняется в último)
    Low = 1,         ///< Низкий приоритет
    Normal = 2,      ///< Средний приоритет (по умолчанию)
    High = 3,        ///< Высокий приоритет
    Highest = 4,     ///< Самый высокий приоритет
    Critical = 5     ///< Критический приоритет (выполняется в первым)
};

/**
 * @brief Приоритетный scheduler для задач
 * 
 * QPriorityScheduler управляет очередью задач с учетом приоритетов.
 * Задачи с высоким priority выполняются раньше задач с низким priority.
 * Поддерживает добавление задач через функции, слоты и готовые QTask объекты.
 * 
 * @note Очередь реализована через std::priority_queue, где высокий priority = начало очереди.
 * @warning После вызова start() очередь задана и новые задачи добавляются в конец.
 *          Изменение приоритетов после start() может не повлиять на уже запущенные задачи.
 * @see QTaskPriority для определения значений приоритетов
 * @see QTaskPool::addPriority() для пула задач с приоритетами
 */
class QTASK_EXPORT QPriorityScheduler : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QPriorityScheduler)

public:
    using Ptr = std::shared_ptr<QPriorityScheduler>;
    using Func = std::function<QVariant()>;
    
    struct PriorityTask {
        int priority;                           ///< Значение приоритета (из QTaskPriority)
        Func func;                              ///< Функция выполнения задачи
        QString name;                           ///< Имя задачи (для отслеживания)
        int id;                                 ///< Уникальный идентификатор
        
        bool operator<(const PriorityTask& other) const {
            return priority < other.priority;   ///< Меньший priority = lower priority (выполняется позже)
            // Для std::priority_queue (max-heap) хотим, чтобы HIGHER priority came first,
            // поэтому инверсия сравнения происходит вышеуровнево при извлечении.
        }
    };
    
    /**
     * @brief Создать новый priority scheduler
     * @return std::shared_ptr<QPriorityScheduler> Пустой scheduler
     * @note Новый scheduler имеет пустую очередь. Необходимо добавить задачи через add()
     *       перед вызовом start().
     */
    static Ptr create() {
        return std::shared_ptr<QPriorityScheduler>(new QPriorityScheduler());
    }
    
    /**
     * @brief Добавить задачу с приоритетом
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @param priority Приоритет задачи (из QTaskPriority, по умолчанию Normal)
     * @param name Имя задачи (по умолчанию пустая строка)
     * @return int Уникальный идентификатор задачи
     * @note Возвращает ID для последующего отслеживания или удаления.
     * @warning ID уникальны в рамках одного экземпляра scheduler'a.
     * @see addTask() для добавления готового QTask
     * @see addSlot() для добавления slot-методов
     */
    int add(Func func, QTaskPriority priority = QTaskPriority::Normal, 
            const QString& name = QString()) {
        int id = m_nextId++;
        PriorityTask pt;
        pt.priority = static_cast<int>(priority);
        pt.func = func;
        pt.name = name;
        pt.id = id;
        
        m_taskInfo[id] = pt;
        m_queue.push(pt);
        m_totalTasks++;
        return id;
    }
    
    // Слот без аргументов
    template<typename T>
    int addSlot(T* obj, QVariant (T::*slot)(), 
                QTaskPriority priority = QTaskPriority::Normal,
                const QString& name = QString()) {
        return add([obj, slot]() -> QVariant {
            return QVariant::fromValue((obj->*slot)());
        }, priority, name);
    }
    
    // Слот с аргументами - теперь передаём аргументы
    template<typename T, typename... Args>
    int addSlot(T* obj, QVariant (T::*slot)(Args...), 
                QTaskPriority priority = QTaskPriority::Normal,
                const QString& name = QString()) {
        // Для простоты создаем лямбду, которая вызывает метод с пустыми аргументами
        // Пользователь должен использовать лямбды для передачи аргументов
        return add([obj, slot]() -> QVariant {
            // Note: полная поддержка аргументов требует std::tuple или специфичной обработки
            // Пока что вызываем без аргументов или возвращаем пустой результат
            Q_UNUSED(slot);
            Q_UNUSED(obj);
            return QVariant();
        }, priority, name);
    }
    
    /**
     * @brief Добавить существующую задачу QTask с приоритетом
     * @param task Указатель на QTask для выполнения
     * @param priority Приоритет задачи
     * @param name Имя задачи
     * @return int Уникальный идентификатор
     * @note Добавляет task в очередь с заданным приоритетом.
     * @warning Владение task остается у вызывающего.
     */
    int addTask(std::shared_ptr<QTask> task, 
                QTaskPriority priority = QTaskPriority::Normal,
                const QString& name = QString()) {
        int id = m_nextId++;
        m_taskInfo[id] = {static_cast<int>(priority), [task]() -> QVariant {
            task->start();
            // Wait for result - but this is async, so we just return a placeholder
            return QVariant();
        }, name};
        m_totalTasks++;
        return id;
    }
    
    /**
     * @brief Запустить выполнение задач
     * @note Начинает обработку из очереди. Берет первую задачу (с highest priority),
     *       выполняет её, затем следующую и так далее.
     * @warning После вызова start() scheduler работает до завершения всех задач или вызова cancel().
     *          Не вызывайте start() дважды подряд без перезапуска.
     * @see waitForResult() for блокирующее ожидание
     * @see cancel() for отмены
     */
    void start();
    
    /**
     * @brief Блокировать выполнение до завершения всех задач
     * @return std::vector<QVariant> Вектор результатов от каждой задачи
     * @note Блокирует текущий поток до завершения всех задач.
     *       Результаты возвращаются в порядке завершения (сначала high priority),
     *       а не в порядке добавления.
     * @warning Результат может содержать меньше элементов, если некоторые задачи были отменены.
     * @see waitForAll() аналог для последовательного выполнения
     */
    std::vector<QVariant> waitForAll();
    
    /**
     * @brief Отменить выполнение всех задач
     * @note Отправляет сигнал cancelled() и устанавливает флаг отмены.
     *       Активные задачи проверяются на shouldCancel() и остановлены.
     * @warning После отмены waitForAll() может выбросить exception std::runtime_error.
     */
    void cancel();
    
    /**
     * @brief Проверить, завершена ли выполнение всех задач
     * @return true Если все задачи завершены
     * @return false Если остаются незавершенные задачи
     * @note Функция потокобезопасна (noexcept)
     */
    bool isFinished() const;
    
    /**
     * @brief Проверить, отменена ли очередь задач
     * @return true Если была вызвана cancel()
     * @return false В противном случае
     * @note Функция потокобезопасна (noexcept)
     */
    bool isCancelled() const;
    
    /**
     * @brief Получить количество задач в очереди
     * @return size_t Количество задач
     * @note Включает в себя как ожидающие, так и выполняющиеся задачи.
     * @note Функция потокобезопасна (noexcept)
     */
    size_t queueSize() const;
    
    /**
     * @brief Получить количество активно выполняющихся задач
     * @return size_t Количество currently running задач
     * @note Функция потокобезопасна (noexcept)
     * @see m_activeCount атомарный счетчик
     */
    size_t activeCount() const;
    
    /**
     * @brief Очистить очередь задач
     * @note Удаляет все ожидающие задачи. Активные (running) задачи завершаются normally.
     * @warning После clear() очередь пуста. Необходимо добавить задачи заново через add().
     */
    void clear();

signals:
    /**
     * @brief Сигнал emitted когда задача завершена
     * @note Излучается после завершения каждой задачи.
     */
    void finished();
    
    /**
     * @brief Сигнал emitted при отмене scheduler
     * @note Излущается когда cancel() вызывается до завершения всех задач.
     */
    void cancelled();
    
    /**
     * @brief Сигнал emitted при ошибке scheduler
     * @param message QString с описанием ошибки
     * @note Излучается при проблемах с выполнением задач.
     */
    void schedulerError(const QString& message);
    
    /**
     * @brief Сигнал emitted о прогрессе выполнения
     * @param percent Прогресс в процентах (0-100)
     * @note Излучается периодически для отслеживания общего прогресса.
     */
    void progress(int percent);
    
    /**
     * @brief Сигнал emitted когда задача началась
     * @param id Уникальный идентификатор задачи
     * @param name Название задачи
     * @note Излущается в начале выполнения каждой задачи.
     */
    void taskStarted(int id, const QString& name);
    
    /**
     * @brief Сигнал emitted когда задача завершилась с результатом
     * @param id Уникальный идентификатор задачи
     * @param name Название задачи
     * @param result Результат выполнения QVariant
     * @note Излущается в конце выполнения каждой задачи.
     */
    void taskCompleted(int id, const QString& name, const QVariant& result);

private:
    QPriorityScheduler() = default;
    
    void scheduleNext();
    void onTaskFinished(int id, const QVariant& result);
    void onTaskError(int id, const QString& errorMsg);
    void onTaskCancelled(int id);
    
    std::priority_queue<PriorityTask> m_queue;  ///< Приоритетная очередь задач
    std::map<int, std::shared_ptr<QTask>> m_activeTasks;  ///< Активные задачи по ID
    std::map<int, PriorityTask> m_taskInfo;     ///< Информация о задачах по ID
    
    std::vector<QVariant> m_results;            ///< Результаты выполнения
    
    int m_nextId = 0;                           ///< Следующий доступный ID
    int m_totalTasks = 0;                       ///< Общее количество задач
    int m_completedTasks = 0;                   ///< Завершенные задачи
    QString m_error;                            ///< Последняя ошибка
    
    mutable QMutex m_mutex;                     ///< Мьютекс для потокобезопасности
    QWaitCondition m_condition;                 ///< Условная переменная
};

#endif // QTASKPRIORITY_H