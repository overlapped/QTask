#ifndef QTASKTIMER_H
#define QTASKTIMER_H

/**
 * @file qtasktimer.h
 * @brief Периодические задачи (Timers)
 * 
 * QTaskTimer предоставляет удобный интерфейс для создания периодических задач
 * с поддержкой одноразовых и повторяющихся задач, задержек перед стартом и
 * обработки ошибок. Идеально подходит для таймеров, обновлений интервала и
 * регулярных проверок.
 * 
 * @code
 * // Создаём таймер с интервалом 1 секунда
 * auto timer = QTaskTimer::create(1000);
 * 
 * timer->add([]() -> QVariant {
 *     qDebug() << "Tick!";
 *     return 0;
 * });
 * 
 * timer->start();
 * 
 * // Остановка через 5 секунд
 * QTimer::singleShot(5000, [timer]() {
 *     timer->stop();
 * });
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include "qfunctiontask.h"
#include "qslottask.h"
#include <QObject>
#include <QTimer>
#include <memory>
#include <functional>
#include <chrono>

/**
 * @brief Периодические задачи (Timers)
 * 
 * QTaskTimer управляет периодическим выполнением задач с использованием QTimer.
 * Поддерживает как одноразовые вызова (singleShot), так и повторяющиеся задачи
 * с настраиваемым количеством повторений и интервалами.
 * 
 * Основные возможности:
 * - Настройка интервала выполнения (в миллисекундах)
 * - Задержка перед первым запуском (withStartDelay)
 * - Одноразовый режим (singleShot) - задача выполнится один раз и остановится
 * - Повторяющиеся задачи с Count repeats (count -1 означает бесконечно)
 * - Обработка ошибок через withErrorHandler
 * - Сигналы для отслеживания состояния (started, stopped, paused, resumed)
 * - Пауза и возобновление работы
 * 
 * @note Все задачи выполняются в потоке, связанном с QTimer.
 * @warning Изменение интервала во время выполнения может привести к неожидаемому поведению.
 *          Рекомендуется настройка перед вызовом start().
 */
class QTASK_EXPORT QTaskTimer : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskTimer)

public:
    using Ptr = std::shared_ptr<QTaskTimer>;
    using Func = std::function<QVariant()>;
    using ErrorHandler = std::function<void(const QString&, int)>;
    
    /**
     * @brief Создать таймер с указанным интервалом
     * @param intervalMs Интервал в миллисекундах (по умолчанию 1000)
     * @return std::shared_ptr<QTaskTimer> Указатель на таймер
     * @note Созданный таймер не начинает выполнение автоматически.
     *       Необходимо вызвать start() для начала.
     * @warning Интервал задается в мс и должен быть > 0. Некорректные значения будут проигнорированы.
     */
    static Ptr create(int intervalMs = 1000);
    
    /**
     * @brief Виртуальный деструктор
     */
    virtual ~QTaskTimer();

    /**
     * @brief Установить интервал выполнения
     * @param intervalMs Новый интервал в миллисекундах
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Новый интервал вступает в силу при следующем срабатывании QTimer.
     * @see create() for создание с начальным интервалом
     */
    QTaskTimer* withInterval(int intervalMs);
    
    /**
     * @brief Установить количество повторений
     * @param count Количество повторений (-1 = бесконечно)
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Если count > 0, таймер остановится после count выполнений.
     *       Если count == -1 (по умолчанию), повторяется бесконечно.
     */
    QTaskTimer* withRepeatCount(int count);
    
    /**
     * @brief Установить одноразовый режим
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Устанавливает m_singleShot = true и repeatCount = 1.
     *       Задача выполнится один раз при старте и остановится.
     */
    QTaskTimer* singleShot();
    
    /**
     * @brief Установить задержку перед первым запуском
     * @param delayMs Задержка в миллисекундах
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Задача не начнется до истечения delayMs после вызова start().
     */
    QTaskTimer* withStartDelay(int delayMs);
    
    /**
     * @brief Установить обработчик ошибок
     * @param handler Функция, вызываемая при каждой ошибке
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Вызывается когда задача выбрасывает exception или setError() в run().
     */
    QTaskTimer* withErrorHandler(ErrorHandler handler);

    /**
     * @brief Добавить задачу для выполнения
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Задача будет выполнена при следующем срабатывании таймера.
     */
    QTaskTimer* add();

    /**
     * @brief Добавить задачу из лямбды (алиаз для add())
     * @tparam Lambda Тип лямбды или функтора
     * @param lambda Лямбда-функция или функтор, возвращающий QVariant
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     * @note Использует std::forward для сохранения категорий значений.
     */
    template<typename Lambda>
    QTaskTimer* addLambda(Lambda&& lambda) {
        return add();
    }

    /**
     * @brief Добавить задачу из слотного метода без аргументов
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода (указатель на член класса объекта QObject)
     * @param obj Указатель на объект
     * @param slot Указатель на метод сигнала-слота
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     */
    template<typename T>
    QTaskTimer* addSlot(T* obj, QVariant (T::*slot)()) {
        // Implementation in .cpp
        return this;
    }

    /**
     * @brief Добавить задачу из слотного метода с параметрами
     * @tparam T Тип объекта, влающего методом
     * @tparam Args Типы аргументов для метода
     * @param obj Указатель на объект
     * @param slot Указатель на метод, принимающий Args...
     * @param args Аргументы для передачи в метод
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     */
    template<typename T, typename... Args>
    QTaskTimer* addSlot(T* obj, QVariant (T::*slot)(Args...), Args... args) {
        // Implementation in .cpp
        return this;
    }

    /**
     * @brief Добавить существующую задачу QTask
     * @param task Указатель на QTask для выполнения
     * @return QTaskTimer* Ссылка на себя для цепочки chaining
     */
    QTaskTimer* addTask(std::shared_ptr<QTask> task);

    /**
     * @brief Запустить таймер
     */
    void start();

    /**
     * @brief Остановить таймер
     */
    void stop();

    /**
     * @brief Приостановить таймер
     */
    void pause();

    /**
     * @brief Возобновить таймер
     */
    void resume();

    /**
     * @brief Проверять, активен ли таймер
     * @return true Если таймер запущен
     * @return false В противном случае
     */
    bool isActive() const;

    /**
     * @brief Проверять, приостановлен ли таймер
     * @return true Если таймер приостановлен
     * @return false В противом случае
     */
    bool isPaused() const;

    /**
     * @brief Возвращает интервал
     * @return int Интервал в миллисекундах
     */
    int interval() const;

    /**
     * @brief Возвращает количество выполненных задач
     * @return int Количество выполненных задач
     */
    int executionCount() const;

    /**
     * @brief Очистить все задачи
     */
    void clear();

signals:
    void started();
    void stopped();
    void paused();
    void resumed();
    void executed(int count, const QVariant& result);
    void timerError(const QString& message, int attempt);
    void finished();

private:
    QTaskTimer(int intervalMs);
    
    void onTimeout();
    void onTaskFinished(const QVariant& result);
    void onTaskError(const QString& error);
    
    QTimer m_timer;
    std::vector<Func> m_tasks;
    std::shared_ptr<QTask> m_currentTask;
    int m_intervalMs;
    int m_repeatCount = -1;
    int m_executionCount = 0;
    int m_startDelayMs = 0;
    bool m_singleShot = false;
    bool m_paused = false;
    int m_remainingRepeats = -1;
    ErrorHandler m_errorHandler;
    bool m_running = false;
};

#endif // QTASKTIMER_H