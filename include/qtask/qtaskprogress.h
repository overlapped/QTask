#ifndef QTASKPROGRESS_H
#define QTASKPROGRESS_H

/**
 * @file qtaskprogress.h
 * @brief Отслеживание прогресса выполнения задач
 * 
 * QTaskProgress предоставляет систему отслеживания прогресса для сложных задач
 * с поддержкой вложенности и весовых коэффициентов.
 * 
 * @code
 * auto progress = QTaskProgress::create();
 * 
 * auto task = progress->add([]() -> QVariant {
 *     // Длительная операция
 *     return result;
 * }, 50); // Вес 50%
 * 
 * progress->start();
 * QObject::connect(progress.get(), &QTaskProgress::progressUpdated,
 *                   [](int percent) {
 *     qDebug() << "Progress:" << percent << "%";
 * });
 * @endcode
 */

#include "qtask_global.h"
#include "qtask.h"
#include "qfunctiontask.h"
#include "qslottask.h"
#include <QObject>
#include <memory>
#include <functional>
#include <vector>

class QTASK_EXPORT QTaskProgress : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QTaskProgress)

public:
    using Ptr = std::shared_ptr<QTaskProgress>;
    using Func = std::function<QVariant()>;

    /**
     * @brief Создаёт объект отслеживания прогресса
     * @return std::shared_ptr<QTaskProgress> Пустой прогресс-трекер
     */
    static Ptr create();

    /**
     * @brief Добавляет задачу с весом
     * @tparam Func Тип вызываемого объекта
     * @param func Функция для выполнения
     * @param weight Вес задачи (0-100)
     * @return std::shared_ptr<QTask> Указатель на задачу
     * @note Вес определяет вклад задачи в общий прогресс.
     * @warning Вес должен быть в диапазоне [0, 100].
     * @see addSubProgress() для создания под-отслеживателей
     */
    template<typename Func>
    std::shared_ptr<QTask> add(Func func, int weight = 100) {
        auto task = QFunctionTask::create(func);
        return addChild(task, weight);
    }

    /**
     * @brief Добавляет задачу из слотного метода с весом
     * @tparam T Тип объекта, влающего методом
     * @tparam Slot Тип метода
     * @param obj Указатель на объект
     * @param slot Указатель на метод сигнала-слота
     * @param weight Вес задачи
     * @return std::shared_ptr<QTask> Указатель на задачу
     */
    template<typename T>
    std::shared_ptr<QTask> addSlot(T* obj, QVariant (T::*slot)(), int weight = 100) {
        return add([obj, slot]() -> QVariant {
            return QVariant::fromValue((obj->*slot)());
        }, weight);
    }

    /**
     * @brief Добавляет дочернюю задачу с весом
     * @param task Указатель на QTask для выполнения
     * @param weight Вес задачи
     * @return std::shared_ptr<QTask> Указатель на задачу
     */
    std::shared_ptr<QTask> addChild(std::shared_ptr<QTask> task, int weight = 100);

    /**
     * @brief Добавляет вложенный прогресс
     * @param weight Вес под-прогресса
     * @return std::shared_ptr<QTaskProgress> Указатель на под-отслеживатель
     */
    std::shared_ptr<QTaskProgress> addSubProgress(int weight = 100);

    /**
     * @brief Запускает выполнение всех задач
     */
    void start();

    /**
     * @brief Блокирующее ожидание завершения
     * @return std::vector<QVariant> Вектор результатов
     */
    std::vector<QVariant> waitForAll();

    /**
     * @brief Отмена выполнения
     */
    void cancel();

    /**
     * @brief Возвращает текущий прогресс (0-100)
     * @return int Прогресс в процентах
     */
    int progress() const;

    /**
     * @brief Возвращает количество задач
     * @return size_t Количество задач
     */
    size_t count() const;

    /**
     * @brief Возвращает количество завершенных задач
     * @return size_t Количество завершенных задач
     */
    size_t completedCount() const;

    /**
     * @brief Проверяет, завершено ли выполнение
     * @return true Если все задачи завершены
     * @return false В противном случае
     */
    bool isFinished() const;

private:
    QTaskProgress() = default;

    struct TaskInfo {
        std::shared_ptr<QTask> task;
        int weight = 100;
        bool completed = false;
        QVariant result;
        int index = -1;
        std::shared_ptr<QTaskProgress> subProgress;
    };

    std::vector<TaskInfo> m_tasks;
    int m_totalWeight = 0;
    int m_completedWeight = 0;
    int m_currentProgress = 0;
    bool m_finished = false;
    bool m_cancelled = false;

    void onTaskCompleted(int index, const QVariant& result);
    void onTaskError(const QString& error);
    void onSubProgressUpdated(int percent);
    void updateProgress();
    void checkAllFinished();
};

#endif // QTASKPROGRESS_H