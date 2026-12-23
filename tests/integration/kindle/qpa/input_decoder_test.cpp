#include "input_decoder.h"

#include <cstdlib>
#include <iostream>

using namespace kindleinput;

static void check(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int main()
{
    TouchDecoder touch;
    std::vector<TouchDecoder::Point> points;
    const auto send = [&](std::uint16_t code, int value) {
        return touch.feed({ kEvAbs, code, value }, points);
    };
    const auto report = [&] { return touch.feed({ kEvSyn, kSynReport, 0 }, points); };

    send(kAbsMtTrackingId, 7);
    send(kAbsMtPositionX, 100);
    send(kAbsMtPositionY, 200);
    check(report() && points.size() == 1 && points[0].state == TouchDecoder::State::Pressed
                  && points[0].x == 100 && points[0].y == 200,
          "A contact must press at its position");
    send(kAbsMtPositionX, 140);
    check(report() && points[0].state == TouchDecoder::State::Moved && points[0].x == 140,
          "A moved contact was not reported");
    send(kAbsMtToolType, kToolPalm);
    check(report() && points.size() == 1 && points[0].palmCancel,
          "A palm flagged after contact must cancel");
    send(kAbsMtTrackingId, -1);
    check(!report() && !touch.anyForwarded(), "A cancelled palm must not release a second time");

    send(kAbsMtTrackingId, 8);
    send(kAbsMtPositionX, 10);
    send(kAbsMtPositionY, 20);
    check(report() && touch.anyForwarded(), "Second contact setup");
    // Sleep and rotation cancel the contacts; one still down stays ignored until it lifts.
    touch.clear();
    send(kAbsMtPositionX, 30);
    check(!report() && !touch.anyForwarded(), "A forgotten contact must stay ignored");

    PenDecoder pen;
    PenDecoder::Frame frame;
    const auto key = [&](std::uint16_t code, int value) {
        pen.feed({ kEvKey, code, value }, frame);
    };
    const auto pens = [&] { return pen.feed({ kEvSyn, kSynReport, 0 }, frame); };
    key(kBtnToolPen, 1);
    check(pens() && frame.enter && !frame.touching, "Hover must enter proximity without contact");
    key(kBtnTouch, 1);
    pen.feed({ kEvAbs, kAbsPressure, 2000 }, frame);
    check(pens() && frame.press && frame.pressure == 2000, "Pen contact must press");
    pen.reset();
    check(pens() && frame.leave && frame.release && !frame.proximity,
          "A reset must release the pen and leave proximity");
    check(!pens(), "An absent pen must send nothing");

    check(orientationFromCode(15) == Orientation::PortraitUp
                  && orientationFromCode(16) == Orientation::PortraitDown
                  && orientationFromCode(0) == Orientation::Unknown,
          "Accelerometer codes");
    std::cout << "Scribe touch, palm, pen and orientation decoding passed.\n";
}
