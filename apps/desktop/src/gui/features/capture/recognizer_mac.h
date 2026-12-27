#ifndef CROSSDESK_GUI_FEATURES_CAPTURE_RECOGNIZER_MAC_H_
#define CROSSDESK_GUI_FEATURES_CAPTURE_RECOGNIZER_MAC_H_

#if defined(__APPLE__)

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "features/capture/ocr_layout.h"

// Text recognition with Apple Vision in a process of its own: YunDesk started once more
// with an argument. The recognizer of the system keeps every model it has ever loaded.
// After too many it refuses all further work until the process ends, and there is no
// way to make it let go. So every picture gets a new process, which is started in
// advance because loading takes a moment.
namespace crossdesk {
namespace capture {

struct RecognizedText {
  std::vector<OcrBlock> lines;
  std::string error;  // empty if it worked, also without any text
};

// A process that waits for one picture. All functions are safe from any thread.
class Recognizer {
 public:
  // Null if the process could not be started.
  static std::shared_ptr<Recognizer> Start();
  ~Recognizer();
  Recognizer(const Recognizer&) = delete;
  Recognizer& operator=(const Recognizer&) = delete;

  // `rgba` has four bytes per pixel without gaps, the top row first. Blocks until the
  // text is there. Works once.
  RecognizedText Recognize(const uint8_t* rgba, int width, int height);
  // Ends the process, whatever it is doing.
  void Stop();
  // It gives up when nothing comes for a while.
  bool Waiting() const;

 private:
  Recognizer(int process, int input, int output);
  int process_;
  int input_;
  int output_;
  std::atomic<bool> stopped_{false};
};

// The system compiles the models for this Mac when an application uses them for the
// first time after an update. Each step does that for a part of them, in a process of
// its own, and takes up to a minute then. Blocks. False if it did not work.
enum class Preparation { Usual, WholeScreen, DensePage, NarrowPage, Hindi, Arabic };
bool PrepareRecognizer(Preparation step);

// The other side: true if the program was started for this, with its exit code. To be
// called first of all in main().
bool RunAsRecognizer(int argc, char** argv, int* exit_code);

// In this process, for the other side and for tests.
RecognizedText RecognizeHere(const uint8_t* rgba, int width, int height);

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__

#endif  // CROSSDESK_GUI_FEATURES_CAPTURE_RECOGNIZER_MAC_H_
