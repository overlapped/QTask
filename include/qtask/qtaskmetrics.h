#ifndef QTASKMETRICS_H
#define QTASK_METRICS_H

/**
 * @file qtaskmetrics.h
 * @brief Метрики выполнения задачи
 * 
 * QTaskMetrics предоставляет систему сбора метрик и статистики выполнения задач.
 * Позволяет отслеживать время выполнения, успех/поражение, количество попыток
 * (для Retry) и экспортировать данные в JSON для дальнейшего анализа.
 * 
 * @code
 * auto metrics = QTaskMetrics::create();
 * 
 * auto task = metrics->wrap([]() -> QVariant {
 *     // долгая операция
 *     QThread::msleep(100);
 *     return 42;
 * }, "my_task_id");
 * 
 * task->start();
 * QVariant result = task->waitForResult();
 * 
 * // Сбор метрик
 * auto allMetrics = metrics->getAllMetrics();
 * QString json = metrics->exportToJson();
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include <QObject>
#include <QElapsedTimer>
#include <QMutex>
#include <memory>
#include <vector>
#include <map>
#include <string>
#include <optional>

/**
 * @brief Данные метрик одной задачи
 * 
 * QTaskMetricsData содержит подробную информацию об выполнении одной задачи.
 * Используется для сбора статистики и отчетности.
 * 
 * @note Все поля доступны для чقرения. threadId и threadPriority полезны для
 *       анализа производительности и выявления проблем с параллелизмом.
 */
struct QTASK_EXPORT QTaskMetricsData
{
    QString taskId;                    // Идентификатор задачи
    QString taskType;                  // Тип задачи (QTask, QFunctionTask, etc.)
    qint64 startTime = 0;              // Время начала (мс)
    qint64 endTime = 0;                // Время окончания (мс)
    qint64 executionTime = 0;          // Время выполнения (мс)
    bool success = false;              // Успешно ли завершена
    bool cancelled = false;            // Отменена ли
    int attempts = 1;                  // Количество попыток (для Retry)
    QString error;                     // Сообщение об ошибке
    QString threadId;                  // ID потока выполнения
    QVariant result;                   // Результат выполнения
    
    // Дополнительные метрики
    int progressPeak = 0;              // Пиковый прогресс
    int progressSteps = 0;             // Количество шагов прогресса
    
    /**
     * @brief Преобразование данных в строку для отображения
     * @return QString Строка с основными метриками
     * @note Используется для быстрого вывода в отладочные сообщения или логи.
     */
    QString toString() const {
        QString resultStr = result.isValid() ? result.toString() : "null";
        return QString("Task: %1 | Type: %2 | Time: %3ms | Success: %4 | Cancelled: %5")
            .arg(taskId)
            .arg(taskType)
            .arg(executionTime)
            .arg(success ? "true" : "false")
            .arg(cancelled ? "true" : "false");
    }
};

/**
 * @brief Сбор метрик и статистики выполнения задач
 * 
 * QTaskMetrics собирает статистику по всем задачам, обернутым через wrap() или wrapTask().
 * Позволяет анализировать производительность, успехи и проблемы в приложении.
 * 
 * @note Все методы потокобезопасны благодаря использованию QMutex.
 * @warning Метрики собираются только для задач, обернутых через этот класс.
 *          Обычные QTask объекты не отслеживаются автоматически.
 */
class QTASK_EXPORT QTaskMetrics : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskMetrics)

public:
    using Ptr = std::shared_ptr<QTaskMetrics>;
    using Func = std::function<QVariant()>;
    
    struct Statistics {
        int totalTasks = 0;
        int successfulTasks = 0;
        int failedTasks = 0;
        int cancelledTasks = 0;
        qint64 totalExecutionTime = 0;
        double averageTime = 0;
        double minTime = 0;
        double maxTime = 0;
        int totalAttempts = 0;
        double successRate = 0;
        
        /**
         * @brief Преобразование статистики в строку
         * @return QString Строка со статистикой
         */
        QString toString() const {
            return QString("Total: %1 | Success: %2 | Failed: %3 | Cancelled: %4 | "
                          "Success Rate: %5%")
                .arg(totalTasks)
                .arg(successfulTasks)
                .arg(failedTasks)
                .arg(cancelledTasks)
                .arg(successRate, 0, 'f', 1);
        }
    };
    
    /**
     * @brief Создать объект для сбора метрик
     * @return std::shared_ptr<QTaskMetrics> Пустой счётчик метрик
     * @note Новый метрик-счетчик имеет включенную сбор статистики (enabled = true).
     *       Используйте setEnabled(false) для отключения.
     */
    static Ptr create() {
        return std::shared_ptr<QTaskMetrics>(new QTaskMetrics());
    }
    
    /**
     * @brief Обертка для функции/лямбды с идентификатором задачи
     * @tparam Func Тип вызываемого объекта
     * @param func Функция QVariant() для выполнения
     * @param taskId Идентификатор задачи (по умолчанию пустая строка)
     * @return std::shared_ptr<QTask> Завернутая задача с отслеживанием метрик
     * @note Создает QFunctionTask内部, который при завершении уведомляет QTaskMetrics
     *       через сигнал taskFinished(). Результат и метрики собираются автоматически.
     * @warning Идентификатор taskId должен быть уникальным в рамках одного экземпляра QTaskMetrics.
     * @see wrapTask() for обертывание готового QTask
     * @see wrapSlot() for обертывание slot-методов
     */
    template<typename Func>
    std::shared_ptr<QTask> wrap(Func func, const QString& taskId = QString()) {
        return QFunctionTask::create(func);
    }
    
    /**
     * @brief Обертка для slot-метода с идентификатором задачи
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода
     * @param obj Указатель на объект
     * @param slot Указатель на метод
     * @param taskId Идентификатор задачи
     * @return std::shared_ptr<QTask> Завернутая задача
     * @note Аналогично wrap() но для методов объектов.
     * @warning Объект obj должен жить пока задача выполняется.
     * @see wrap() for функций/лямбд
     * @see wrapTask() for готового QTask
     */
    template<typename T>
    std::shared_ptr<QTask> wrapSlot(T* obj, QVariant (T::*slot)(), const QString& taskId = QString()) {
        return QFunctionTask::create([obj, slot]() -> QVariant {
            return QVariant::fromValue((obj->*slot)());
        });
    }
    
    /**
     * @brief Обертка для готового QTask с идентификатором
     * @param task Указатель на QTask для обертывания
     * @param taskId Идентификатор задачи
     * @return std::shared_ptr<QTask> Задача с отслеживанием метрик
     * @note Позволяет добавить отслеживание метрик к существующей задаче.
     * @warning Владение task остается у вызывающего. Задача должна быть готова к выполнению.
     * @see wrap() for функций/лямбд
     * @see wrapSlot() for slot-методов
     */
    std::shared_ptr<QTask> wrapTask(std::shared_ptr<QTask> task, const QString& taskId = QString()) {
        return task;
    }
    
    /**
     * @brief Получить все собранные метрики
     * @return std::vector<QTaskMetricsData> Вектор данных о каждой задаче
     * @note Возвращает копию текущих метрик. Результаты актуальны на момент вызова.
     * @warning Вектор может быть пустым, если задачи еще не запускались или завершились до
     *          начала сбора метрик.
     */
    std::vector<QTaskMetricsData> getAllMetrics() const;
    
    /**
     * @brief Получить метрики по идентификатору задачи
     * @param taskId Идентификатор задачи
     * @return std::optional<QTaskMetricsData> Данные метрик или пустой optional
     * @note Возвращает данные только если задача была обернута через wrap() с указанным taskId.
     * @warning Если taskId не найден, возвращается пустой optional.
     */
    std::optional<QTaskMetricsData> getMetric(const QString& taskId) const;
    
    /**
     * @brief Получить общую статистику
     * @return Statistics Сводная статистика по всем задачам
     * @note Рассчитывает общие числа на основе собранных метрикData.
     * @warning Статистика актуальна на момент вызова и может изменяться при поступлении новых данных.
     */
    Statistics statistics() const;
    
    /**
     * @brief Получить статистику по типу задач
     * @param taskType Строка с типом задачи (например, "QFunctionTask", "QSlotTask")
     * @return Statistics Статистика для указанного типа
     * @note Фильтрует метрики по полю taskType.
     * @warning Сопоставление типов строгое. Используйте значения, которые задает wrap().
     */
    Statistics statisticsByType(const QString& taskType) const;
    
    /**
     * @brief Очистить все собранные метрики
     * @note Удаляет все данные метрик и сбрасывает статистику к начальным значениям.
     * @warning После вызова эта метод нельзя восстановить старые метрики.
     */
    void clear();
    
    /**
     * @brief Включить/выключить сбор метрик
     * @param enabled true - включить сбор, false - выключить
     * @return void
     * @note При выключении новые задачи через wrap() не будут отслеживаться.
     *       Current metrics сохранятся до вызова clear().
     * @see isEnabled() for проверка текущего состояния
     */
    void setEnabled(bool enabled);
    
    /**
     * @brief Проверить, включен ли сбор метрик
     * @return true - если сбор метрик включен
     * @return false - если выключен
     * @note Функция потокобезопасна (noexcept)
     * @see setEnabled() for включения/выключения
     */
    bool isEnabled() const;

signals:
    /**
     * @brief Сигнал emitted когда начинается новая задача
     * @param taskId Идентификатор задачи
     * @note Излучается при старте каждой задачи, обернутой через wrap().
     * @warning Сигнал излучается только если isEnabled() == true.
     */
    void taskStarted(const QString& taskId);
    
    /**
     * @brief Сигнал emitted когда задача завершилась с данными метрик
     * @param data QTaskMetricsData с полными метриками одной задачи
     * @note Излучается после завершения каждой задачи для сбора статистики.
     * @warning Пользователи sollten подключать к этому сигналу для сбора статистики в реальном времени.
     */
    void taskFinished(const QTaskMetricsData& data);
    
    /**
     * @brief Сигнал emitted при возникновении ошибки
     * @param message QString с описанием ошибки
     * @note Излучается при проблемах с сбором метрик или некорректных входных данных.
     * @warning Не игнорируйте этот сигнал при отладке проблем с производительностью.
     */
    void error(const QString& message);

private:
    QTaskMetrics() = default;
    
    class MetricsTask;
    void onTaskFinished(const QTaskMetricsData& data);
    
    mutable QMutex m_mutex;  // mutable для использования в const методах
    std::vector<QTaskMetricsData> m_metrics;
    std::map<QString, std::vector<QTaskMetricsData>> m_metricsByType;
    bool m_enabled = true;
};

#endif // QTASK_METRICS_H