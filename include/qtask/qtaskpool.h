#ifndef QTASKPOOL_H
#define QTASKPOOL_H

/**
 * @file qtaskpool.h
 * @brief Пул параллельных задач
 * 
 * QTaskPool управляет запуском множества задач с ограничением на количество
 * параллельных выполнений. Используется для распределения задач на несколько
 * потоков с контролем одновременности.
 * 
 * @code
 * // Создание пула на 3 параллельные задачи
 * auto pool = QTaskPool::create(3);
 * 
 * // Добавление задач (автоматически ограничивается 3 одновременно)
 * pool->add([]() -> QVariant { return task1(); });
 * pool->add([]() -> QVariant { return task2(); });
 * pool->add([]() -> QVariant { return task3(); });
 * pool->add([]() -> QVariant { return task4(); }); // Ждёт освобождения
 * 
 * // Добавление с приоритетом (выше = раньше)
 * pool->addPriority([]() -> QVariant { return low(); }, 0);
 * pool->addPriority([]() -> QVariant { return high(); }, 100);
 * 
 * // Отмена всех задач
 * pool->cancel();
 * 
 * // Ожидание завершения всех задач
 * auto results = pool->waitForAll();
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
 * @brief Пул параллельных задач
 * 
 * QTaskPool управляет запуском множества задач с ограничением на количество
 * параллельных выполнений. По умолчанию максимум 4 одновременно running задач.
 * 
 * Особенности:
 * - Автоматическое планирование задач при добавлении новых
 * - Поддержка приоритетов задач
 * - Отмена всех задач одним вызовом
 * - Сигналы для отслеживания прогресса и событий
 * - Потокобезопасность через QMutex/QWaitCondition
 * 
 * @note Все задачи выполняются в пуле потоков Qt. Результаты собираются через waitForAll().
 * @warning Объекты, захватываемые в лямбдах или func, должны быть потокобезопасными
 * или жить длительное время по сравнению с выполнением задач.
 */
class QTASK_EXPORT QTaskPool : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskPool)

public:
    using Ptr = std::shared_ptr<QTaskPool>;

    /**
     * @brief Создать пул задач с заданным максимальным количеством параллельных задач
     * @param maxConcurrent Максимальное количество одновременно running задач (по умолчанию 4)
     * @return std::shared_ptr<QTaskPool> Указатель на пул задач
     * @note Если maxConcurrent <= 0, используется значение по умолчанию (4)
     * @warning Превышение количества задач не приведет к ошибке, они будут queued до освобождения слотов
     */
    static Ptr create(int maxConcurrent = 4) {
        return std::shared_ptr<QTaskPool>(new QTaskPool(maxConcurrent));
    }

    /**
     * @brief Добавить задачу для выполнения
     * @tparam Func Тип вызываемого объекта (лямбда, std::function, функция)
     * @param func Функция QVariant() для выполнения в пуле задач
     * @return QTaskPool* Указатель на себя для цепочки вызовов (chaining)
     * @note Задача будет добавлена в очередь. Если пул уже запущен, задача планируется немедленно.
     *       Если достигнут лимит m_maxConcurrent, задача будет ждать освобождения слота.
     * @warning Функция должна быть потокобезопасной, так как будет выполнена в рабочем потоке пула.
     * @see addLambda() как альтернатива для лямбд
     * @see addTask() для добавления уже созданных QTask объектов
     */
    template<typename Func>
    QTaskPool* add(Func func) {
        m_queue.push([func]() -> QVariant {
            return func();
        });
        // Если уже запущены, планируем следующую задачу
        if (m_started) {
            scheduleNext();
        }
        return this;
    }

    /**
     * @brief Добавить задачу с использованием лямбды (алиаз для add())
     * @tparam Lambda Тип лямбды или функтора
     * @param lambda Лямбда-функция или функтор, возвращающий QVariant
     * @return QTaskPool* Указатель на себя для цепочки вызовов (chaining)
     * @note Использует std::forward для сохранения категорий значений (lvalue/rvalue).
     *       Эквивалентно add(std::forward<Lambda>(lambda)).
     */
    template<typename Lambda>
    QTaskPool* addLambda(Lambda&& lambda) {
        return add(std::forward<Lambda>(lambda));
    }

    /**
     * @brief Добавить задачу из слотного метода без аргументов
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода (указатель на член класса объекта QObject)
     * @param obj Указатель на объект
     * @param slot Указатель на метод сигнала-слота
     * @return QTaskPool* Указатель на себя для цепочки вызовов (chaining)
     * @note Метод вызывается без аргументов. Результат упаковывается в QVariant.
     * @warning Объект obj должен жить пока задача выполняется в пуле.
     */
    template<typename T>
    QTaskPool* addSlot(T* obj, QVariant (T::*slot)()) {
        return add([obj, slot]() -> QVariant {
            return QVariant::fromValue((obj->*slot)());
        });
    }

    /**
     * @brief Добавить задачу из слотного метода с переменным количеством аргументов
     * @tparam T Тип объекта, влающего методом
     * @tparam Args Типы аргументов для метода
     * @param obj Указатель на объект
     * @param slot Указатель на метод, принимающий Args...
     * @param args Аргументы для передачи в метод
     * @return QTaskPool* Указатель на себя для цепочки вызовов (chaining)
     * @note Метод вызывается как (obj->*slot)(args...). Результат упаковывается в QVariant.
     * @warning Объект obj должен жить пока задача выполняется в пуле.
     */
    template<typename T, typename... Args>
    QTaskPool* addSlot(T* obj, QVariant (T::*slot)(Args...), Args... args) {
        return add([obj, slot, args...]() -> QVariant {
            return QVariant::fromValue((obj->*slot)(args...));
        });
    }

    /**
     * @brief Добавить существующую задачу QTask в пул
     * @param task Указатель на QTask для выполнения
     * @return QTaskPool* Указатель на себя для цепочки вызовов (chaining)
     * @note Задача выполняется так, как если бы её функция была добавлена через add().
     *       Результат будет доступен через waitForAll().
     * @warning Владение task передается пулу. Не удаляйте task пока он выполняется в пуле.
     */
    QTaskPool* addTask(std::shared_ptr<QTask> task);

    /**
     * @brief Добавить задачу с приоритетом
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @param priority Приоритет задачи (чем выше, тем раньше будет выполнена)
     * @return QTaskPool* Указатель на себя для цепочки вызовов (chaining)
     * @note Задачи с приоритетом выполняются перед задачами без приоритета при выборе следующей задачи.
     *       Приоритет 0 - самый низкий, 100 - высокий (по умолчанию Normal).
     * @see QTaskPriority для определения значений приоритетов
     */
    template<typename Func>
    QTaskPool* addPriority(Func func, int priority = 0) {
        m_priorityQueue.push({priority, [func]() -> QVariant {
            return func();
        }});
        if (m_started) {
            scheduleNext();
        }
        return this;
    }

    /**
     * @brief Запустить выполнение задач в пуле
     * @note Если не вызвать explicitly, задачи начнут выполняться автоматически
     *       при добавлении первой задачи через start().
     * @warning После вызова start() новые задачи добавляются в очередь, но планирование
     *          начинается только при вызове scheduleNext() или добавлении новой задачи.
     */
    void start();

    /**
     * @brief Блокировать выполнение до завершения всех задач
     * @return std::vector<QVariant> Вектор результатов от каждой задачи в порядке добавления
     * @throws std::runtime_error Если некоторые задачи были отменены
     * @note Блокирует текущий поток до завершения всех задач.
     *       Результаты возвращаются в том порядке, в котором задачи были добавлены через add().
     * @warning Если некоторые задачи были отменены, в векторе результатов может быть меньше элементов,
     *          чем было добавлено задач. Неконечные результаты заменяются на пустой QVariant.
     */
    std::vector<QVariant> waitForAll();

    /**
     * @brief Отменить выполнение всех задач в пуле
     * @note Отправляет сигнал cancelled() и устанавливает флаг отмены.
     *       Все активные задачи будут проверены на shouldCancel() и остановлены.
     * @warning После отмены waitForAll() может выбросить исключение std::runtime_error
     *          если проверяется m_cancelled флаг.
     */
    void cancel();

    /**
     * @brief Проверить, завершено ли выполнение всех задач
     * @return true Если все задачи завершены (успешно, с ошибкой или отменены)
     * @return false Если остаются незавершенные задачи
     * @note Функция потокобезопасна (noexcept)
     */
    bool isFinished() const;

    /**
     * @brief Проверить, отменена ли пул задач
     * @return true Если пул был отменен через cancel()
     * @return false В противном случае
     * @note Функция потокобезопасна (noexcept)
     */
    bool isCancelled() const;

    /**
     * @brief Получить текущий прогресс выполнения (в процентах)
     * @return int Значение прогресса от 0 до 100 (приблизительно)
     * @note Значение зависит от количества завершенных задач и их весов.
     * @note Функция потокобезопасна (noexcept)
     * @see progress() в QTask для базового понятия прогресса
     */
    int progress() const;

    /**
     * @brief Получить количество задач в очереди
     * @return size_t Количество задач, ожидающих выполнения
     * @note Функция потокобезопасна (noexcept)
     */
    size_t queueSize() const;

    /**
     * @brief Получить количество активно выполняющихся задач
     * @return size_t Количество задач, currently running
     * @note Функция потокобезопасна (noexcept)
     * @see m_activeCount для атомарного подсчета
     */
    size_t activeCount() const;

    /**
     * @brief Получить текущее максимальное количество параллельных задач
     * @return int Текущее ограничение concurrent задач
     * @note Может изменяться вызовом setMaxConcurrent() в ходе работы
     * @note Функция потокобезопасна (noexcept)
     */
    int maxConcurrent() const;

    /**
     * @brief Установить новое максимальное количество параллельных задач
     * @param max Новое значение ограничения (по умолчанию 4)
     * @note Новое значение вступает в силу сразу. Действующие задачи могут быть прерваны
     *       при следующем планировании через scheduleNext().
     * @warning Изменение максимального количества во время выполнения может привести к
     *          неожиданному поведению. Рекомендуется устанавливать перед стартом.
     */
    void setMaxConcurrent(int max);

    /**
     * @brief Очистить очередь задач (удаляет незапущенные задачи)
     * @note Удаляет все задачи из очереди, которые еще не начали выполнение.
     *       Активные (running) задачи завершаются normally.
     * @warning После вызова эта метод нельзя восстановить удаленные задачи.
     */
    void clearQueue();

private:
    /**
     * @brief Конструктор пула задач (приватный, используйте create())
     * @param maxConcurrent Максимальное количество одновременно running задач
     * @internal Не вызывайте напрямую, используйте QTaskPool::create()
     */
    QTaskPool(int maxConcurrent);

    /**
     * @brief Планирование следующей задачи из очереди
     * @detail Внутренний метод, вызывается после завершения задачи или добавления новой.
     *         Выбирает следующую задачу на основе приоритетов и текущего состояния.
     * @note Thread-safe. Вызывается из рабочих потоков и главного потока.
     * @warning Не вызывайте рекурсивно без необходимости, могут возникнуть deadlocks.
     */
    void scheduleNext();

    /**
     * @brief Обработать завершение задачи с результатом
     * @param result QVariant с результатом выполненной задачи
     * @internal Вызывается из рабочих потоков через межпоточные сигналы
     */
    void onTaskFinished(const QVariant& result);

    /**
     * @brief Обработать ошибку в задаче
     * @param errorMsg QString с описанием ошибки
     * @internal Вызывается из рабочих потоков при исключении в run()
     */
    void onTaskError(const QString& errorMsg);

    /**
     * @brief Обработать отмену задачи
     * @internal Вызывается при вызове cancel() или при обнаружении shouldCancel() в run()
     */
    void onTaskCancelled();

    /**
     * @brief Добавить результат в коллекцию результатов
     * @param result QVariant с результатом задачи
     * @internal Обновляет m_results и уведомляет ожидающие потоки
     */
    void addResult(const QVariant& result);

    /**
     * @brief Проверить, завершены ли все задачи
     * @return true Если все задачи завершены (успешно, с ошибкой или отменены)
     * @internal Используется internally for waitForAll() completion detection
     */
    bool isAllFinished() const;

private:
    int m_maxConcurrent;                          ///< Максимальное количество одновременно running задач
    std::atomic<int> m_activeCount{0};            ///< Атомарный счетчик активных задач
    std::atomic<bool> m_finished{false};          ///< Флаг завершения всех задач
    std::atomic<bool> m_cancelled{false};         ///< Флаг отмены всех задач
    std::atomic<bool> m_started{false};           ///< Флаг запуска пула
    std::atomic<int> m_completedCount{0};         ///< Атомарный счетчик завершенных задач
    int m_totalCount = 0;                         ///< Общее количество добавленных задач
    QString m_error;                              ///< Последнее ошибка, если была

    std::queue<std::function<QVariant()>> m_queue;        ///< Очередь задач FIFO
    std::priority_queue<PriorityTask> m_priorityQueue;    ///< Очередь с приоритетами

    bool m_usePriorityQueue = false;              ///< Флаг использования приоритетной очереди

    std::vector<std::shared_ptr<QTask>> m_activeTasks;  ///< Активные (running) задачи
    std::vector<QVariant> m_results;                ///< Результаты всех задач

    mutable QMutex m_mutex;                         ///< Мьютекс для защиты общих данных
    QWaitCondition m_condition;                     ///< Условная переменная для ожидания завершения
};

/**
 * @struct QTaskPool::PriorityTask
 * @brief Задача с приоритетом для использования в приоритетной очереди
 * 
 * Структура используется внутренним приоритетным хранилищем QTaskPool.
 * Задачи с большим значением priority выполняются раньше.
 */
struct PriorityTask {
    int priority;                           ///< Значение приоритета (выше = раньше)
    std::function<QVariant()> func;         ///< Функция выполнения задачи
    
    bool operator<(const PriorityTask& other) const {
        return priority < other.priority;   ///< Меньший priority = lower priority (выполняется позже)
    }
};

#endif // QTASKPOOL_H