#ifndef QTASKGROUP_H
#define QTASKGROUP_H

/**
 * @file qtaskgroup.h
 * @brief Группа задач с возможностью ожидания всех или любой
 * 
 * QTaskGroup позволяет управлять группой задач и ожидать их завершения
 * с поддержкой различных стратегий: waitForAll() (все задачи) или waitForAny()
 * (любая задача). Поддерживает отслеживание прогресса, отмену и обработку ошибок.
 * 
 * @code
 * // Ожидание завершения всех задач
 * auto group = QTaskGroup::create();
 * group->add([]() -> QVariant { return task1(); });
 * group->add([]() -> QVariant { return task2(); });
 * group->add([]() -> QVariant { return task3(); });
 * 
 * group->start();
 * auto results = group->waitForAll();
 * 
 * // Ожидание любой завершенной задачи
 * auto anyResult = group->waitForAny();
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include "qfunctiontask.h"
#include "qslottask.h"
#include <QObject>
#include <vector>
#include <memory>
#include <functional>
#include <atomic>
#include <QMutex>
#include <QWaitCondition>

/**
 * @brief Группа задач с возможностью ожидания всех или любой
 * 
 * QTaskGroup управляет коллекцией задач и предоставляет механизмы для
 * ожидания различных сценариев завершения:
 * - waitForAll(): ждет завершения всех задач
 * - waitForAny(): ждет завершения любой одной задачи
 * 
 * Поддерживает:
 * - Добавление задач через функции, слоты или существующие QTask объекты
 * - Отслеживание прогресса выполнения
 * - Отмену всех задач одним вызовом
 * - Сигналы для реагирования на события finished/started
 * - Обработку ошибок в отдельных задачах
 * 
 * @note По умолчанию задачи начинают выполнение при вызове start().
 * @warning Группа не владеет задачами, владение оставляет вызывающий код.
 *          Задачи должны быть потокобезопасными или жить длительное время.
 */
class QTASK_EXPORT QTaskGroup : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskGroup)

public:
    using Ptr = std::shared_ptr<QTaskGroup>;

    /**
     * @brief Создать пустую группу задач
     * @return std::shared_ptr<QTaskGroup> Пустая группа для добавления задач
     * @note Новая группа имеет 0 задач. Необходимо добавить задачи через add() перед start().
     */
    static Ptr create() {
        return std::shared_ptr<QTaskGroup>(new QTaskGroup());
    }

    /**
     * @brief Добавить задачу из функции/лямбды
     * @tparam Func Тип вызываемого объекта (лямбда, std::function<QVariant()>)
     * @param func Функция для выполнения
     * @return QTaskGroup* Указатель на себя для цепочки вызовов (chaining)
     * @note Создает внутренне QFunctionTask и добавляет его в группу.
     *       Задача начнет выполнение при вызове start().
     * @warning Функция должна быть потокобезопасной.
     * @see addTask() для добавления готового QTask объекта
     * @see addSlot() для добавления slot-методов
     */
    template<typename Func>
    QTaskGroup* add(Func func) {
        auto task = QFunctionTask::create(func);
        addTask(task);
        return this;
    }

    /**
     * @brief Добавить задачу из лямбды с идеальными аргументами
     * @tparam Lambda Тип лямбды или функтора
     * @param lambda Лямбда-функция или функтор, возвращающий QVariant
     * @return QTaskGroup* Указатель на себя для цепочки вызовов (chaining)
     * @note Использует std::forward для сохранения категорий значений.
     *       Эквивалентно add(std::forward<Lambda>(lambda)).
     */
    template<typename Lambda>
    QTaskGroup* addLambda(Lambda&& lambda) {
        return add(std::forward<Lambda>(lambda));
    }

    /**
     * @brief Добавить задачу из слотного метода без аргументов
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода (указатель на член класса объекта QObject)
     * @param obj Указатель на объект
     * @param slot Указатель на метод сигнала-слота
     * @return QTaskGroup* Указатель на себя для цепочки вызовов (chaining)
     * @note Метод вызывается без аргументов. Результат упаковывается в QVariant.
     * @warning Объект obj должен жить пока задача выполняется в группе.
     * @see addSlotWithArgs() для методов с аргументами
     */
    template<typename T>
    QTaskGroup* addSlot(T* obj, QVariant (T::*slot)()) {
        auto task = QSlotTask::createSlot(obj, slot);
        addTask(task);
        return this;
    }

    /**
     * @brief Добавить задачу из слотного метода с переменным аргументами
     * @tparam T Тип объекта, влающего методом
     * @tparam Args Типы аргументов для метода
     * @param obj Указатель на объект
     * @param slot Указатель на метод, принимающий Args...
     * @param args Аргументы для передачи в метод
     * @return QTaskGroup* Указатель на себя для цепочки вызовов (chaining)
     * @note Метод вызывается как (obj->*slot)(args...). Результат упаковывается в QVariant.
     * @warning Объект obj должен жить пока задача выполняется в группе.
     * @see addSlot() для методов без аргументов
     */
    template<typename T, typename... Args>
    QTaskGroup* addSlot(T* obj, QVariant (T::*slot)(Args...), Args... args) {
        auto task = QSlotTask::createSlot(obj, slot, args...);
        addTask(task);
        return this;
    }

    /**
     * @brief Добавить существующую задачу QTask в группу
     * @param task Указатель на QTask для выполнения
     * @return QTaskGroup* Указатель на себя для цепочки вызовов (chaining)
     * @note Задача добавляется в группу и начнет выполнение при вызове start().
     * @warning Владение task передается группе. Не удаляйте task пока он выполняется в группе.
     */
    QTaskGroup* addTask(std::shared_ptr<QTask> task);

    /**
     * @brief Запустить выполнение всех задач в группе
     * @note Начинает асинхронное выполнение всех добавленных задач.
     *       Задачи выполняются параллельно в отдельных потоках.
     * @warning После вызова start() задачи начинают выполняться. Не добавляйте новые задачи
     *          без перезапуска группы (start() не повторяет выполнение уже запущенных задач).
     * @see waitForAll() for блокирующее ожидание завершения всех задач
     * @see waitForAny() for ожидание любой задачи
     * @see cancel() for отмены выполнения
     */
    void start();

    /**
     * @brief Блокировать выполнение до завершения всех задач
     * @return std::vector<QVariant> Вектор результатов от каждой задачи в порядке добавления
     * @throws std::runtime_error Если некоторые задачи были отменены или имеют ошибки
     * @note Блокирует текущий поток до завершения всех задач.
     *       Результаты возвращаются в том порядке, в котором задачи были добавлены через add().
     * @warning Если некоторые задачи были отменены, в векторе результатов может быть меньше элементов,
     *          чем было добавлено задач. Неконечные результаты заменяются на пустой QVariant.
     * @see waitForAny() for более быстрого возврата при наличии множества задач
     */
    std::vector<QVariant> waitForAll();

    /**
     * @brief Блокировать выполнение до завершения любой задачи
     * @return QVariant Результат первой завершенной задачи
     * @throws std::runtime_error Если завершенная задача имеет ошибку
     * @note Блокирует текущий поток до завершения любой одной задачи.
     *       Результат представляет собой результат первой завершенной задачи.
     * @warning Если завершенная задача имела ошибку (setError), может быть выброшено исключение.
     * @return пустой QVariant, если группы не было задач или все были отменены
     * @see waitForAll() for ожидания завершения всех задач
     */
    QVariant waitForAny();

    /**
     * @brief Отменить выполнение всех задач в группе
     * @note Отправляет сигнал cancelled() и устанавливает флаг отмены.
     *       Все активные задачи будут проверены на shouldCancel() и остановлены.
     * @warning После отмены waitForAll() или waitForAny() могут выбросить исключение
     *          std::runtime_error из-за отмененного состояния.
     */
    void cancel();

    /**
     * @brief Проверить, завершена ли все задачи в группе
     * @return true Если все задачи завершены (успешно, с ошибкой или отменены)
     * @return false Если остаются незавершенные задачи
     * @note Функция потокобезопасна (noexcept)
     */
    bool isFinished() const;

    /**
     * @brief Проверить, отменена ли группа задач
     * @return true Если группа была отменена через cancel()
     * @return false В противном случае
     * @note Функция потокобезопасна (noexcept)
     */
    bool isCancelled() const;

    /**
     * @brief Получить количество задач в группе
     * @return size_t Количество добавленных задач
     * @note Включает в себя как запущенные, так и незапущенные (до start()) задачи.
     * @note Функция потокобезопасна (noexcept)
     */
    size_t count() const;

    /**
     * @brief Получить количество завершенных задач
     * @return size_t Количество задач с completed == true
     * @note Функция потокобезопасна (noexcept)
     * @see completedCount() для различения отмененных и успешных завершений
     */
    size_t completedCount() const;

    /**
     * @brief Получить текущий прогресс выполнения (0-100)
     * @return int Значение прогресса от 0 до 100
     * @note Рассчитывается как отношение завершенного веса к общему весу всех задач.
     * @note Функция потокобезопасна (noexcept)
     * @see progress() в QTask для базового понятия прогресса
     */
    int progress() const;

    /**
     * @brief Получить текст ошибки при завершении с ошибкой
     * @return QString Сообщение об ошибке (пустая строка если ошибок нет)
     * @note Функция потокобезопасна (noexcept)
     * @warning Содержит ошибку из первой встреченной задачи с ошибкой.
     */
    QString error() const;

signals:
    /**
     * @brief Сигнал emitted когда все задачи завершены
     * @note Излучается после завершения waitForAll() или при естественном завершении всех задач.
     */
    void allFinished();

    /**
     * @brief Сигнал emitted вместе со всеми результатами завершения
     * @param results std::vector<QVariant> с результатами от каждой задачи
     * @note Излучается вместе с allFinished(), содержит результаты в том же порядке,
     *         что и при добавлении задач через add().
     * @warning Результаты могут включать пустые QVariant для отмененных задач.
     */
    void allFinished(const std::vector<QVariant>& results);

    /**
     * @brief Сигнал emitted когда завершается любая задача
     * @param result QVariant с результатом первой завершенной задачи
     * @note Излучается при вызове waitForAny() или при автоматическом обнаружении первой завершенной.
     * @warning После излучения могут продолжать выполняться оставшиеся задачи.
     */
    void anyFinished(const QVariant& result);

    /**
     * @brief Сигнал emitted при отмене группы задач
     * @note Излущается когда cancel() вызывается до завершения всех задач.
     * @warning После излучения задачи все еще могут завершаться в зависимости от времени.
     */
    void cancelled();

    /**
     * @brief Сигнал emitted при возникновении ошибки в любой задаче
     * @param message QString с описанием ошибки, включая информацию о задаче
     * @note Излучается когда любая задача вызывает setError() или выбрасывает exception в run().
     * @warning Сигнал может излучаться несколько раз для разных задач с разными сообщениями.
     */
    void taskError(const QString& message);

    /**
     * @brief Сигнал emitted при старте задачи (с ее индексом)
     * @param index Индекс задачи в порядке добавления (0-based)
     * @note Излучается для каждой задачи при её начальном запуске.
     * @note Составные сигналы taskStarted и taskCompleted закомментированы в пользу
     *       более общего подхода через сигналы completed/error.
     * @warning Индексы соответствуют порядку добавления через add(), а не порядку выполнения.
     */
    // void taskStarted(int index); // Убрано - используйте сигналы ниже
    // void taskStarted(int index); // Убрано

signals:
    // void taskStarted(int index); // Убрано
    // void taskStarted(int index); // Убрано

private:
    QTaskGroup() = default;

    struct TaskInfo {
        std::shared_ptr<QTask> task;
        QVariant result;
        bool completed = false;
        bool hasError = false;
        int index = -1;
    };

    std::vector<TaskInfo> m_tasks;
    std::atomic<bool> m_finished{false};
    std::atomic<bool> m_cancelled{false};
    std::atomic<int> m_completedCount{0};
    int m_totalTasks = 0;
    QString m_error;

    mutable QMutex m_mutex;
    QWaitCondition m_condition;

    void onTaskStarted(int index);
    void onTaskFinished(int index, const QVariant& result);
    void onTaskError(int index, const QString& error);
    void onTaskCancelled(int index);
    void checkAllFinished();
    void checkAnyFinished(int index);
};

#endif // QTASKGROUP_H