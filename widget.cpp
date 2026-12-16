#include "widget.h"
#include "./ui_widget.h"

static bool loadOne(QPixmap &pm, const QString &path, QStringList *failed)
{
    if (pm.load(path))
        return true;
    if (failed)
        failed->append(path);
    return false;
}

static bool loadArr(QVector<QPixmap> &arr, const QString &base,
                    const QString &prefix, int count, QStringList *failed)
{
    arr.resize(count);
    bool ok = true;
    for (int i = 0; i < count; ++i) {
        const QString path = base + QString("%1_%2.png")
        .arg(prefix).arg(i, 2, 10, QChar('0'));
        if (!loadOne(arr[i], path, failed))
            ok = false;
    }
    return ok;
}

bool Widget::loadXiaoCaiQuanImages(QStringList *failedPaths)
{
    const QString base = "D:/解包资源/小财犬/images/";
    bool allOk = true;

    allOk &= loadOne(img_0001, base + "img_0001.png", failedPaths);
    allOk &= loadOne(img_0002, base + "img_0002.png", failedPaths);
    allOk &= loadOne(img_0003, base + "img_0003.png", failedPaths);
    allOk &= loadOne(img_0004, base + "img_0004.png", failedPaths);
    allOk &= loadOne(img_0005, base + "img_0005.png", failedPaths);
    allOk &= loadOne(img_0006, base + "img_0006.png", failedPaths);
    allOk &= loadOne(preview,  base + "preview.png",  failedPaths);

    allOk &= loadArr(img_arr_0000, base, "img_arr_0000", 24, failedPaths);
    allOk &= loadArr(img_arr_0001, base, "img_arr_0001", 10, failedPaths);
    allOk &= loadArr(img_arr_0002, base, "img_arr_0002", 18, failedPaths);
    allOk &= loadArr(img_arr_0003, base, "img_arr_0003", 11, failedPaths);
    allOk &= loadArr(img_arr_0004, base, "img_arr_0004",  7, failedPaths);
    allOk &= loadArr(img_arr_0005, base, "img_arr_0005",  7, failedPaths);
    allOk &= loadArr(img_arr_0006, base, "img_arr_0006", 10, failedPaths);
    allOk &= loadArr(img_arr_0007, base, "img_arr_0007", 10, failedPaths);
    allOk &= loadArr(img_arr_0008, base, "img_arr_0008", 11, failedPaths);
    allOk &= loadArr(img_arr_0009, base, "img_arr_0009", 12, failedPaths);
    allOk &= loadArr(img_arr_0010, base, "img_arr_0010", 10, failedPaths);

    return allOk;
}

void Widget::paintEvent(QPaintEvent *event)
{
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

    p.fillRect(rect(), QColor("#000000"));

    QRect rcClient(rect().adjusted(1, 1, -1, -1));
    QPoint ptCenter = rcClient.center();


    // 背景
    p.drawPixmap(rcClient, img_0001);


    // 财神
    {
        auto& img = img_arr_0000.at(caishen_count % img_arr_0000.length());
        p.drawPixmap(ptCenter.x() - img.width() / 2, ptCenter.y() - img.height() / 2 + 50, img);
    }

    // 4字祝福
    {
        auto& img = img_arr_0005.at(5);
        p.drawPixmap(ptCenter.x() - img.width() / 2 + 6, ptCenter.y() - img.height() / 2 + 145, img);
    }

    // 天气
    {
        // 天气文字
        auto& img1 = img_arr_0002.at(0);
        p.drawPixmap(70, 106, img1);

        // 天气数字
        auto& img2 = img_arr_0001.at(1);
        p.drawPixmap(85, 132, img2);

        auto& img3 = img_arr_0001.at(2);
        p.drawPixmap(95, 132, img3);
    }

    // 星期 日期
    {
        // 星期
        auto& img1 = img_arr_0004.at(0);
        p.drawPixmap(345, 110, img1);

        // 天气数字
        auto& img2 = img_arr_0001.at(1);
        p.drawPixmap(345, 136, img2);

        auto& img3 = img_arr_0001.at(2);
        p.drawPixmap(355, 136, img3);

        // 天气数字
        auto& img4 = img_arr_0001.at(1);
        p.drawPixmap(375, 136, img4);

        auto& img5 = img_arr_0001.at(2);
        p.drawPixmap(385, 136, img5);
    }

    // 时间
    {
        int x = 124;
        int y = 68;
        int w = 52;
        auto& img1 = img_arr_0006.at(0);
        p.drawPixmap(x, y, img1);

        x += w;
        auto& img2 = img_arr_0006.at(1);
        p.drawPixmap(x, y, img2);

        x += w + 20;
        auto& img3 = img_arr_0006.at(2);
        p.drawPixmap(x, y, img3);

        x += w;
        auto& img4 = img_arr_0006.at(3);
        p.drawPixmap(x, y, img4);
    }

    p.drawPixmap(rcClient, img_0005);
}

void Widget::timerEvent(QTimerEvent *event)
{
    caishen_count++;
    update();
}

Widget::Widget(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::Widget)
{
    ui->setupUi(this);


    QStringList failed;
    if (!loadXiaoCaiQuanImages(&failed)) {
        qWarning() << "资源加载失败:" << failed;
    } else {
        qDebug() << "资源全部加载成功";
    }

    setFixedSize(466, 466);
    startTimer(60);
}

Widget::~Widget()
{
    delete ui;
}
