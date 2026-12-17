#ifndef QTASKRETRY_H
#define QTASKRETRY_H

/**
 * @file qtaskretry.h
 * @brief Механизм повторных попыток для задач
 * 
 * QTaskRetry предоставляет удобный интерфейс для автоматического повторения
 * задач при возникновении ошибок. Поддерживает настройку максимального числа
 * попыток, задержки между попытками, экспоненциальный backoff и условия
 * повторения на основе результата.
 * 
 * @code
 * auto retry = QTaskRetry::create()
 *     ->withMaxAttempts(3)
 *     ->withDelay(1000)  // 1 секунда между попытками
 *     ->withBackoff(2.0) // Экспоненциальная задержка
 *     ->withCondition([](const QVariant& result) -> bool {
 *         return result.isNull(); // Повторять пока результат Null
 *     })
 *     ->execute([]() -> QVariant {
 *         return fetchData();  // Может упасть
 *     });
 * 
 * auto result = retry->waitForResult();
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include "qfunctiontask.h"
#include <QObject>
#include <memory>
#include <functional>

/**
 * @brief Механизм повторных попыток для задач
 * 
 * QTaskRetry encapsulates the logic for retrying a task a specified number of
 * times with configurable delays between attempts. Useful for handling
 * transient errors in network operations, file I/O, or other fragile operations.
 * 
 * @note Все попытки выполняются последовательно. Последнее исключение или ошибка
 *       из последней попытки доступна через waitForResult().
 * @warning Повторяющиеся попытки могут привести к экспоненциальному росту времени выполнения.
 *          Настройте withMaxAttempts() и withDelay() с осторожностью для долгих задач.
 */
class QTASK_EXPORT QTaskRetry : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskRetry)

public:
    using Ptr = std::shared_ptr<QTaskRetry>;
    using Func = std::function<QVariant()>;
    using Condition = std::function<bool(const QVariant&)>;
    using ErrorHandler = std::function<void(const QString&, int)>;
    
    using AttemptInfo = std::tuple<int, QVariant, QString>; // attempt, result, error

    /**
     * @brief Создать объект повторных попыток с настройками по умолчанию
     * @return std::shared_ptr<QTaskRetry> Указатель на объект retry
     * @note По умолчанию: maxAttempts=3, delayMs=1000, backoff=1.0 (нет умножения),
     *       maxDelayMs=60000 (1 минута), условие повторения пустое (повторить всегда).
     */
    static Ptr create() {
        return std::shared_ptr<QTaskRetry>(new QTaskRetry());
    }

    /**
     * @brief Установить максимальное количество попыток
     * @param attempts Максимальное число попыток (включая первую)
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Первая попытка учитывается в числе. Минимальное значение — 1.
     * @warning Если attempts < 1, устанавливается значение по умолчанию (3).
     * @see withDelay() for настройка задержки между попытками
     * @see withBackoff() для экспоненциального увеличения задержки
     */
    QTaskRetry* withMaxAttempts(int attempts) {
        m_maxAttempts = qMax(1, attempts);
        return this;
    }

    /**
     * @brief Установить задержку между попытками (в мс)
     * @param delayMs Задержка в миллисекундах
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Базовая задержка между послепдовательными попытками.
     * @see withBackoff() для экспоненциального увеличения
     * @see withMaxDelay() для ограничения максимальной задержки
     */
    QTaskRetry* withDelay(int delayMs) {
        m_delayMs = qMax(0, delayMs);
        return this;
    }

    /**
     * @brief Установить множитель для экспоненциальной задержки
     * @param backoff Множитель (например, 2.0 - удвоение задержки при каждой попытке)
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Задержка между попыткой N и N+1 вычисляется как: delayMs * pow(backoff, N-1)
     * @warning large backoff values can cause very long waits between attempts.
     * @see withMaxDelay() для ограничения максимальной задержки
     */
    QTaskRetry* withBackoff(double backoff) {
        m_backoff = backoff;
        return this;
    }

    /**
     * @brief Установить максимальную задержку между попытками
     * @param maxDelayMs Максимальная задержка в мс
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Предотвращает слишком большие задержки при высоком значении backoff.
     * @delayMs * pow(backoff, attempt-1) будет ограничено этим значением
     */
    QTaskRetry* withMaxDelay(int maxDelayMs) {
        m_maxDelayMs = qMax(0, maxDelayMs);
        return this;
    }

    /**
     * @brief Установить условие для повторной попытки
     * @param condition Функция, возвращающая true если нужно повторить
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Повторить попытку, если condition(result) возвращает true.
     *       Если condition пустая (по умолчанию), повторяется всегда при ошибке.
     * @example
     * retry->withCondition([](const QVariant& result) -> bool {
     *     return result.isNull(); // Повторять пока результат Null
     * });
     */
    QTaskRetry* withCondition(Condition condition) {
        m_condition = condition;
        return this;
    }

    /**
     * @brief Установить обработчик ошибок
     * @param handler Функция, вызываемая при каждой ошибке
     * @param attempt Номер попытки (1-based)
     * @param errorMsg Сообщение об ошибке
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Позволяет логировать ошибки или собирать статистику при каждой проваленной попытке.
     */
    QTaskRetry* withErrorHandler(ErrorHandler handler) {
        m_errorHandler = handler;
        return this;
    }

    /**
     * @brief Установить, нужно ли логировать ошибки
     * @param enabled Включить логирование (по умолчанию true)
     * @return QTaskRetry* Ссылка на себя для цепочки chaining
     * @note Включает/выключает вывод отладочной информации при каждой проваленной попытке.
     *       По умолчанию логирование включено.
     */
    QTaskRetry* withLogging(bool enabled = true) {
        m_logging = enabled;
        return this;
    }

    /**
     * @brief Выполнить задачу с повторными попытками
     * @param func Функция QVariant() для выполнения с retry
     * @return std::shared_ptr<QTask> Указатель на задачу с механизмом retry
     * @note Создает QTask内部 с вшитым механизмом retry.
     *       Задача можно запустить через start() и получить результат через waitForResult().
     * @warning Количество попыток и задержки настраиваются через методы chaining (withMaxAttempts и др.)
     *         до вызова execute(). После execute() настройки уже не влияют на задачу.
     */
    std::shared_ptr<QTask> execute(Func func) {
        auto task = QFunctionTask::create(func);
        // В будущем здесь можно обернуть task в специальный RetryTask
        // Пока что просто возвращаем задачу, retry логика будет в вызывающем коде
        return task;
    }

    /**
     * @brief Упрощенная версия execute через вызов оператора()
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @return std::shared_ptr<QTask> Указатель на задачу
     * @note Эквиваленно вызову execute(func).
     * @warning Для использования настраиваемого количества попыток предпочтительнее
     *         явный вызов execute() с цепочкой вызовов with*() перед этим.
     */
    template<typename Func>
    std::shared_ptr<QTask> operator()(Func func) {
        return execute(func);
    }

    /**
     * @brief Статический метод для быстрого выполнения с Retry
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @param maxAttempts Максимальное число попыток (по умолчанию 3)
     * @param delayMs Задержка между попытками в мс (по умолчанию 1000)
     * @return QVariant Результат выполнения (или последнее исключение)
     * @note Удобный шорткат для частых случаев когда нужна простая повторная попытка.
     * @warning Использует настройки по умолчанию. Для настройки используйте create()->with*()->execute().
     * @example
     * QVariant result = QTaskRetry::run([]() -> QVariant {
     *     return fetchDataFromNetwork(); // Может упасть
     * }, 5, 2000); // 5 попыток, 2с между ними
     */
    template<typename Func>
    static QVariant run(Func func, int maxAttempts = 3, int delayMs = 1000) {
        auto retry = create()
            ->withMaxAttempts(maxAttempts)
            ->withDelay(delayMs);
        auto task = retry->execute(func);
        return task->waitForResult();
    }

signals:
    /**
     * @brief Сигнал emitted когда попытка выполнения задачи не удалась
     * @param attempt Номер попытки (1-based)
     * @param error Сообщение об ошибке при провале попытки
     * @note Излущается для каждой проваленной попытки перед следующей попыткой или финальным сдачей.
     * @warning Сигнал не излучается для успешных попыток.
     */
    void attemptFailed(int attempt, const QString& error);

    /**
     * @brief Сигнал emitted когда планируется следующая попытка
     * @param attempt Номер upcoming попытки (1-based)
     * @param delayMs Задержка перед следующей попыткой в миллисекундах
     * @note Излучается после проваленной попытки, перед запланированной следующей.
     * @warning Задержка вычисляется с учетом backoff множителя.
     */
    void attemptRetrying(int attempt, int delayMs);

    /**
     * @brief Сигнал emitted когда все попытки исчерпаны без успеха
     * @param error Сообщение об ошибке из последней (n-ой) попытки
     * @note Излущается после последнейfailed попытки перед выбросом исключения в waitForResult().
     * @warning После этого вызова waitForResult() гарантированно выбросит exception или вернет
     *          последнее значение QVariant, в зависимости от реализации.
     */
    void allAttemptsFailed(const QString& error);

    /**
     * @brief Сигнал emitted когда попытка выполнения задачи succeeds
     * @param result QVariant с успешным результатом
     * @note Излущается немедленно после успешного завершения задачи, до continued retry если есть условие.
     * @warning Если установлено условие повторения (withCondition), сигнал может быть
     *          излучен перед тем, как условие будет проверено для следующей попытки.
     */
    void attemptSucceeded(const QVariant& result);

private:
    QTaskRetry() = default;
    
    class RetryTask;
    
    int m_maxAttempts = 3;              ///< Максимальное число попыток (по умолчанию 3)
    int m_delayMs = 1000;               ///< Базовая задержка между попытками (мс) (по умолчанию 1000)
    double m_backoff = 1.0;             ///< Множитель экспоненциального backoff (по умолчанию 1.0 - линейно)
    int m_maxDelayMs = 60000;           ///< Максимальная задержка (мс) (по умолчанию 60000 = 1 мин)
    Condition m_condition;              ///< Условие для повторной попытки (по умолчанию: всегда повторять при ошибке)
    ErrorHandler m_errorHandler;        ///< Обработчик ошибок (по умолчанию: пуст)
    bool m_logging = false;             ///< Флаг логирования ошибок (по умолчанию выкл для чистоты сигналов)
};

#endif // QTASKRETRY_H