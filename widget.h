#ifndef WIDGET_H
#define WIDGET_H

#include <QWidget>
#include <QPixmap>
#include <QPainter>

QT_BEGIN_NAMESPACE
namespace Ui {
class Widget;
}
QT_END_NAMESPACE

class Widget : public QWidget
{
    Q_OBJECT

public:
    explicit Widget(QWidget *parent = nullptr);
    ~Widget() override;

    bool loadXiaoCaiQuanImages(QStringList *failedPaths);

private:
    Ui::Widget *ui;

    // 单图定义
    QPixmap img_0001;  // 背景
    QPixmap img_0002;
    QPixmap img_0003;
    QPixmap img_0004;
    QPixmap img_0005;
    QPixmap img_0006;
    QPixmap preview;

    // 序列帧定义
    QVector<QPixmap> img_arr_0000;
    QVector<QPixmap> img_arr_0001;
    QVector<QPixmap> img_arr_0002;
    QVector<QPixmap> img_arr_0003;
    QVector<QPixmap> img_arr_0004;
    QVector<QPixmap> img_arr_0005;
    QVector<QPixmap> img_arr_0006;
    QVector<QPixmap> img_arr_0007;
    QVector<QPixmap> img_arr_0008;
    QVector<QPixmap> img_arr_0009;
    QVector<QPixmap> img_arr_0010;

    // QWidget interface
protected:
    void paintEvent(QPaintEvent *event);

    // QObject interface
protected:
    void timerEvent(QTimerEvent *event);

    uint caishen_count = 0;
};
#endif // WIDGET_H
