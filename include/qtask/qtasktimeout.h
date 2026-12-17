#ifndef QTASKTIMEOUT_H
#define QTASKTIMEOUT_H

/**
 * @file qtasktimeout.h
 * @brief Таймаут выполнения задачи
 * 
 * QTaskTimeout предоставляет механизм ограничения времени выполнения задачи.
 * Если задача не завершается в течение заданного времени, она будет отменена
 * и сгенерировано сигнал timedOut(). Поддерживает пользовательские обработчики
 * успеха и ошибок.
 * 
 * @code
 * // Выполнение задачи с таймаутом 5 секунд
 * auto result = QTaskTimeout::run([]() -> QVariant {
 *     // simulate long operation
 *     QThread::msleep(10000); // это trogger timedOut
 *     return 42;
 * }, 5000); // 5 секунд таймаута
 * 
 * if (result.isValid()) {
 *     qDebug() << "Result:" << result.toInt();
 * } else {
 *     qDebug() << "Task timed out!";
 * }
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

/**
 * @brief Таймаут выполнения задачи
 * 
 * QTaskTimeout оборачивает выполнение задачи в ограничитель времени.
 * Если задача не завершается в течение timeoutMs, она автоматически отменяется.
 * 
 * @note Таймер работает в отдельном потоке QTimer. Вызов waitForResult() будет
 *       блокироваться до завершения задачи или истечения времени.
 * @warning Если задача зацикливается без возможности отмены, таймаут гарантированно
 *          сработает, но ресурсы задачи могут не быть корректно очищены без обработки cancelled().
 * @see QTask::cancel() for ручной отмены
 * @see QTask::waitForResult() for получения результата после таймаута
 */
class QTASK_EXPORT QTaskTimeout : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskTimeout)

public:
    using Ptr = std::shared_ptr<QTaskTimeout>;
    using Func = std::function<QVariant()>;
    using ErrorHandler = std::function<void(const QString&)>;
    using CancelHandler = std::function<void()>;
    
    /**
     * @brief Создать объект таймаута с заданным значением по умолчанию (5000 мс = 5 сек)
     * @param timeoutMs Максимальное время выполнения в миллисекундах (по умолчанию 5000)
     * @return std::shared_ptr<QTaskTimeout> Указатель на объект таймаута
     * @note По умолчанию timeoutMs = 5000 (5 секунд). Может быть изменен через withTimeout().
     * @warning Короткие таймауты могут Prematurely прекращать legitimate задачи.
     * @see withTimeout() for изменение значения
     * @see withAutoCancel() for включения/выключения автоматической отмены
     */
    static Ptr create(int timeoutMs = 5000) {
        return std::shared_ptr<QTaskTimeout>(new QTaskTimeout(timeoutMs));
    }

    /**
     * @brief Установить новое значение таймаута
     * @param timeoutMs Новое время выполнения в миллисекундах
     * @return QTaskTimeout* Ссылка на себя для цепочки chaining
     * @note Новое значение вступает в силу для следующего execute().
     * @warning Если задача уже выполняется, изменение таймаута не повлияет на текущий запуск.
     */
    QTaskTimeout* withTimeout(int timeoutMs) {
        m_timeoutMs = qMax(0, timeoutMs);
        return this;
    }

    /**
     * @brief Установить обработчик ошибок
     * @param handler Функция, вызываемая при ошибке
     * @param errorMsg Сообщение об ошибке
     * @return QTaskTimeout* Ссылка на себя для цепочки chaining
     * @note Вызывается когда задача выбрасывает exception или вызывает setError().
     * @see timerError() для сигнализации через сигналы Qt
     */
    QTaskTimeout* withErrorHandler(ErrorHandler handler) {
        m_errorHandler = handler;
        return this;
    }

    /**
     * @brief Установить обработчик автоматической отмены
     * @param handler Функция, вызываемая при autoCancel или таймауте
     * @return QTaskTimeout* Ссылка на себя для цепочки chaining
     * @note Позволяет выполнять очистку ресурсов при автоматическом отмене.
     */
    QTaskTimeout* withCancelHandler(CancelHandler handler) {
        m_cancelHandler = handler;
        return this;
    }

    /**
     * @brief Включить или отключить автоматическую отмену при таймауте
     * @param autoCancel true - отменять задачу при таймауте, false - просто ждать завершения
     * @return QTaskTimeout* Ссылка на себя для цепочки chaining
     * @note По умолчанию autoCancel = true.
     * @warning При autoCancel = false задача будет продолжена до завершения даже после таймаута,
     *          но результат waitForResult() может быть недоступен или иным образом обработан.
     */
    QTaskTimeout* withAutoCancel(bool autoCancel = true) {
        m_autoCancel = autoCancel;
        return this;
    }

    /**
     * @brief Выполнить задачу с таймаутом
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения с таймаутом
     * @return std::shared_ptr<QTask> Указатель на задачу с механизмом таймаута
     * @note Создает QTask и запускает его с监控ом таймера.
     * @warning Результат waitForResult() после истечения времени не определен.
     *         Используйте сAutoCancel=true для автоматической отмены.
     */
    template<typename Func>
    std::shared_ptr<QTask> execute(Func func) {
        auto task = QFunctionTask::create(func);
        m_task = task;
        return task;
    }

    /**
     * @brief Выполнить задачу из слотного метода без аргументов
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода (указатель на член класса объекта QObject)
     * @param obj Указатель на объект
     * @param slot Указатель на метод сигнала-слота
     * @return std::shared_ptr<QTask> Указатель на задачу
     * @note Метод вызывается без аргументов. Результат упаковывается в QVariant.
     */
    template<typename T>
    std::shared_ptr<QTask> executeSlot(T* obj, QVariant (T::*slot)()) {
        return execute([obj, slot]() -> QVariant {
            return QVariant::fromValue((obj->*slot)());
        });
    }

    /**
     * @brief Выполнить задачу из слотного метода с переменными аргументами
     * @tparam T Тип объекта, влающего методом
     * @tparam Args Типы аргументов для метода
     * @param obj Указатель на объект
     * @param slot Указатель на метод, принимающий Args...
     * @param args Аргументы для передачи в метод
     * @return std::shared_ptr<QTask> Указатель на задачу
     * @note Метод вызывается как (obj->*slot)(args...). Результат упаковывается в QVariant.
     */
    template<typename T, typename... Args>
    std::shared_ptr<QTask> executeSlot(T* obj, QVariant (T::*slot)(Args...), Args... args) {
        return execute([obj, slot, args...]() -> QVariant {
            return QVariant::fromValue((obj->*slot)(args...));
        });
    }

    /**
     * @brief Статический метод для быстрого выполнения с таймаутом
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @param timeoutMs Время ожидания в миллисекундах (по умолчанию 5000)
     * @return QVariant Результат выполнения или выброшенное исключение
     * @note Удобный шорткат: создает таймер, выполняет задачу и ждет результата.
     * @warning Если задача не завершается в течение timeoutMs, выброшено исключение std::runtime_error
     *         с сообщением "Task timed out after X ms".
     * @example
     * QVariant result = QTaskTimeout::runWithDefault([]() -> QVariant {
     *     return fetchFromNetwork(); // может упасть по таймауту
     * }, QVariant(), 3000); // 3 сек, с default пустым QVariant
     */
    template<typename Func>
    static QVariant run(Func func, int timeoutMs = 5000) {
        auto timeout = create(timeoutMs);
        auto task = timeout->execute(func);
        task->start();
        return task->waitForResult();
    }

    /**
     * @brief Статический метод с значением по умолчанию при таймауте
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @param defaultValue Значение, которое вернется при истечении таймаута
     * @param timeoutMs Время ожидания в миллисекундах (по умолчанию 5000)
     * @return QVariant Результат выполнения или defaultValue при таймауте
     * @note Пытается выполнить run(func, timeoutMs) и перехватывает исключения.
     *       При таймауте возвращает defaultValue вместо бросания exception.
     * @warning defaultValue используется только при перехвате exception от таймаута.
     * @see run() for базовый метод без default значения
     */
    template<typename Func>
    static QVariant runWithDefault(Func func, const QVariant& defaultValue, int timeoutMs = 5000) {
        try {
            return run(func, timeoutMs);
        } catch (const std::exception&) {
            return defaultValue;
        }
    }

public Q_SLOTS:
    /**
     * @brief Внутренний слот для запуска таймера отмены
     * @internal Вызывается QTimer при истечении timeoutMs
     * @note Запускает отмену задачи через task->cancel()
     */
    void startTimeoutTimer();

    /**
     * @brief Внутренний слот для обработки успешного завершения задачи
     * @param error Сообщение об ошибке (пустая строка если успех)
     * @internal Вызывается когда task->finished().emit() с последующим наблюдением результата
     */
    void onTaskSuccess();

    /**
     * @brief Внутренний слот для обработки ошибки задачи
     * @param error Сообщение об ошибке от задачи
     * @internal Вызывается когда task->taskError().emit() или setError()
     */
    void onTaskError(const QString& error);

private:
    QTaskTimeout(int timeoutMs);

    class TimeoutTask;
    void onTimeout();
    void onTaskCancelled();
    
    int m_timeoutMs;                              ///< Максимальное время выполнения (мс)
    bool m_autoCancel = true;                     ///< Автоматическая отмены при таймауте
    bool m_timedOut = false;                      ///< Флаг истечения таймаута
    bool m_taskFinished = false;                  ///< Флаг завершения задачи
    bool m_timerStarted = false;                  ///< Флаг запуска таймера
    ErrorHandler m_errorHandler;                  ///< Обработчик ошибок
    CancelHandler m_cancelHandler;                ///< Обработчик отмены
    std::shared_ptr<QTask> m_task;                ///< Задача под таймаутом
};

#endif // QTASKTIMEOUT_H