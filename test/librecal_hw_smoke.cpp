#include "core/librecal.h"
#include <QCoreApplication>
#include <cstdio>

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    const QString port=argc>1?QString::fromLocal8Bit(argv[1]):QStringLiteral("COM5");
    LibreCal cal;
    QString error;
    if(!cal.open(port,&error)){std::fprintf(stderr,"LibreCAL open failed: %s\n",error.toUtf8().constData());return 2;}
    std::printf("IDN: %s\n",cal.idn().toUtf8().constData());
    const double temp=cal.getTemperature(&error);
    if(!error.isEmpty()){std::fprintf(stderr,"temperature failed: %s\n",error.toUtf8().constData());return 3;}
    std::printf("temperature: %.2f C\n",temp);
    QString state=cal.portState(1,&error);
    if(!error.isEmpty()){std::fprintf(stderr,"port query failed: %s\n",error.toUtf8().constData());return 4;}
    std::printf("port 1: %s\n",state.toUtf8().constData());
    QStringList sets;
    if(!cal.listCoefficientSets(&sets,&error)){std::fprintf(stderr,"list failed: %s\n",error.toUtf8().constData());return 5;}
    std::printf("sets: %d; first=%s\n",int(sets.size()),sets.isEmpty()?"(none)":sets.first().toUtf8().constData());
    LibreCalCoefficients coeff;
    if(!cal.getCoefficients(QStringLiteral("FACTORY"),QStringLiteral("P1_OPEN"),&coeff,&error)){
        std::fprintf(stderr,"stream failed: %s\n",error.toUtf8().constData());return 6;
    }
    std::printf("streamed: %d points %.0f..%.0f Hz, S11(0)=(%.6f,%+.6f)\n",
                int(coeff.freqs.size()),coeff.freqs.first(),coeff.freqs.last(),coeff.s11.first().real(),coeff.s11.first().imag());
    cal.close();
    return 0;
}
