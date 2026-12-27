#include "features/capture/recognizer_mac.h"

#if defined(__APPLE__)

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <Vision/Vision.h>

#include <fcntl.h>
#include <mach-o/dyld.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <nlohmann/json.hpp>

extern char** environ;

namespace crossdesk {
namespace capture {

namespace {

constexpr char kArgument[] = "--recognize-text";
// Set for the other side, which must never start another one.
constexpr char kInside[] = "YUNDESK_RECOGNIZER";
constexpr const char* kSteps[] = {"usual", "screen", "dense", "narrow", "hindi", "arabic"};
constexpr uint32_t kMagic = 0x31524459;  // "YDR1"
constexpr int kLargestSide = 40000;
// A process that nobody uses ends after this time.
constexpr int kIdleMilliseconds = 60 * 1000;
constexpr int kLongestSeconds = 180;

std::string Text(NSString* string) { return string.UTF8String ?: ""; }

VNRecognizeTextRequest* MakeRequest() {
  VNRecognizeTextRequest* request = [[VNRecognizeTextRequest alloc] init];
  request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
  request.usesLanguageCorrection = YES;
  // Without this Korean is not read at all.
  request.automaticallyDetectsLanguage = YES;
  request.recognitionLanguages = @[ @"zh-Hans", @"zh-Hant", @"en-US", @"ja-JP", @"ko-KR" ];
  return request;
}

CGImageRef MakeImage(const uint8_t* rgba, int width, int height) {
  const size_t row = static_cast<size_t>(width) * 4;
  CGDataProviderRef provider = CGDataProviderCreateWithData(nullptr, rgba, row * height, nullptr);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGImageRef image = CGImageCreate(
      static_cast<size_t>(width), static_cast<size_t>(height), 8, 32, row, space,
      static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast) | static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big),
      provider, nullptr, false, kCGRenderingIntentDefault);
  CGColorSpaceRelease(space);
  CGDataProviderRelease(provider);
  return image;
}

// A part of the picture, enlarged. The recognizer overlooks less that way.
CGImageRef MakePart(CGImageRef image, const PixelArea& area, double scale) {
  CGImageRef part = CGImageCreateWithImageInRect(image, CGRectMake(area.x, area.y, area.w, area.h));
  if (!part || scale == 1.0) return part;
  const size_t width = static_cast<size_t>(area.w * scale);
  const size_t height = static_cast<size_t>(area.h * scale);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(nullptr, width, height, 8, 0, space,
                                           static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast));
  CGColorSpaceRelease(space);
  if (!ctx) return part;
  CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
  CGContextDrawImage(ctx, CGRectMake(0, 0, width, height), part);
  CGImageRelease(part);
  CGImageRef larger = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  return larger;
}

// The lines in `area`, placed on the whole picture of `width` by `height`.
std::string ReadArea(CGImageRef image, const PixelArea& area, double scale, std::vector<OcrBlock>& lines) {
  const double width = CGImageGetWidth(image);
  const double height = CGImageGetHeight(image);
  CGImageRef part = MakePart(image, area, scale);
  if (!part) return "no picture";
  VNRecognizeTextRequest* request = MakeRequest();
  VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithCGImage:part options:@{}];
  NSError* error = nil;
  const BOOL done = [handler performRequests:@[ request ] error:&error];
  CGImageRelease(part);
  if (!done || error) return error ? Text(error.localizedDescription) : "failed";

  for (VNRecognizedTextObservation* observation in request.results) {
    VNRecognizedText* text = [observation topCandidates:1].firstObject;
    if (text.string.length == 0) continue;
    const CGRect box = observation.boundingBox;
    const auto across = [&](double x) { return (area.x + x * area.w) / width; };
    OcrBlock line;
    line.text = Text(text.string);
    line.x = across(box.origin.x);
    line.y = (area.y + (1.0 - CGRectGetMaxY(box)) * area.h) / height;
    line.w = box.size.width * area.w / width;
    line.h = box.size.height * area.h / height;
    NSString* string = text.string;
    for (NSUInteger i = 0; i < string.length;) {
      const NSRange range = [string rangeOfComposedCharacterSequenceAtIndex:i];
      OcrCharacter character;
      character.text = Text([string substringWithRange:range]);
      if (VNRectangleObservation* place = [text boundingBoxForRange:range error:nil]) {
        character.x = across(place.boundingBox.origin.x);
        character.w = place.boundingBox.size.width * area.w / width;
      }
      line.characters.push_back(std::move(character));
      i = NSMaxRange(range);
    }
    SpreadCharacters(line.characters, line.x, line.w);
    lines.push_back(std::move(line));
  }
  return {};
}

struct Part {
  PixelArea area;
  double scale = 1.0;
  bool extra = false;  // left out when it takes too long
  std::vector<OcrBlock> lines = {};
  std::string error = {};
};

void AddEnlarged(std::vector<Part>& parts, const std::vector<PixelArea>& areas) {
  for (const PixelArea& area : areas) parts.push_back({area, std::max(area.w, area.h) <= 3000 ? 2.0 : 1.0, true});
}

// One after the other, or `readers` at a time.
void ReadParts(CGImageRef image, std::vector<Part>& parts, size_t readers = 1) {
  constexpr CFTimeInterval kLongest = 4.0;  // a photograph may look like text
  // From the end of the first one: the system may have to compile its models before,
  // which takes much longer than all the reading.
  std::atomic<CFTimeInterval> begin{0.0};
  std::atomic<size_t> next{0};
  const auto read = [&] {
    for (size_t i = next++; i < parts.size(); i = next++) {
      Part& part = parts[i];
      if (part.extra && begin > 0.0 && CACurrentMediaTime() - begin > kLongest) continue;
      @autoreleasepool {
        part.error = ReadArea(image, part.area, part.scale, part.lines);
      }
      CFTimeInterval none = 0.0;
      begin.compare_exchange_strong(none, CACurrentMediaTime());
    }
  };
  std::vector<std::thread> others;
  while (others.size() + 1 < std::min(readers, parts.size())) others.emplace_back(read);
  read();
  for (std::thread& other : others) other.join();
}

// A large picture with small text, read only in enlarged pieces. That takes about half
// of the time of reading the whole picture first. False when the pieces are too many to
// be sure that they are all, or have no text; then nothing is found.
bool ReadSmallText(CGImageRef image, const uint8_t* rgba, int width, int height, std::vector<OcrBlock>& lines) {
  constexpr size_t kMost = 24;
  const std::vector<PixelArea> areas = FindUnreadText(rgba, width, height, {}, kMost + 1);
  if (areas.empty() || areas.size() > kMost) return false;
  std::vector<Part> parts;
  AddEnlarged(parts, areas);
  for (Part& part : parts) part.extra = false;  // nothing else reads them
  ReadParts(image, parts, 3);
  for (Part& part : parts) {
    if (!part.error.empty()) {
      lines.clear();
      return false;
    }
    ReplaceLines(lines, std::move(part.lines));
  }
  if (lines.empty()) return false;
  // Text that hardly stands out, such as gray on black.
  std::vector<Part> faint;
  AddEnlarged(faint, FindUnreadText(rgba, width, height, lines, 4, kFaintEdge));
  ReadParts(image, faint, 3);
  for (Part& part : faint) AddNewLines(lines, std::move(part.lines));
  return true;
}

// Reads a made-up page, only to have everything loaded that this needs.
bool TryOut(int width, int height, int lines, NSString* language, NSString* sample) {
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(nullptr, width, height, 8, 0, space,
                                           static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast));
  CGColorSpaceRelease(space);
  if (!ctx) return false;
  CGContextSetGrayFillColor(ctx, 1.0, 1.0);
  CGContextFillRect(ctx, CGRectMake(0, 0, width, height));
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
  for (int i = 0; i < lines; ++i) {
    [(sample ?: i % 2 ? @"Some text to read" : @"一些可以识别的文字")
           drawAtPoint:NSMakePoint(20 + i % 3 * (width / 3), height - (i / 3 + 1) * height / (lines / 3 + 2))
        withAttributes:@{NSFontAttributeName : [NSFont systemFontOfSize:14]}];
  }
  [NSGraphicsContext restoreGraphicsState];
  CGImageRef picture = CGBitmapContextCreateImage(ctx);
  CGContextRelease(ctx);
  if (!picture) return false;
  VNRecognizeTextRequest* request = MakeRequest();
  if (language) {
    request.automaticallyDetectsLanguage = NO;
    request.recognitionLanguages = @[ language ];
  }
  VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithCGImage:picture options:@{}];
  const BOOL done = [handler performRequests:@[ request ] error:nil];
  CGImageRelease(picture);
  return done;
}

// Recognizes a page like those of a chat or an article in two languages. Some of what
// the system compiles is only asked for by such pages, and nothing tells what.
bool TryOutPage(int width, int height, double font, double distance) {
  static NSArray<NSString*>* const chinese = @[ @"会议", @"资料", @"下午", @"完成", @"设计", @"问题", @"文档", @"测试", @"安排", @"价格", @"项目", @"我们", @"需要", @"已经", @"可以", @"明天", @"检查", @"修改", @"发送", @"报告" ];
  static NSArray<NSString*>* const english = @[ @"the", @"meeting", @"was", @"moved", @"please", @"bring", @"documents", @"window", @"choose", @"language", @"open", @"settings", @"with", @"report", @"after", @"update", @"system", @"about" ];
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(pixels.data(), width, height, 8, static_cast<size_t>(width) * 4, space,
                                           static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast));
  CGColorSpaceRelease(space);
  if (!ctx) return false;
  CGContextSetGrayFillColor(ctx, 1.0, 1.0);
  CGContextFillRect(ctx, CGRectMake(0, 0, width, height));
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
  NSDictionary* attributes = @{NSFontAttributeName : [NSFont systemFontOfSize:font]};
  unsigned random = 7;
  bool latin = false;
  for (double y = height - 2.0 * distance; y > font; y -= distance, latin = !latin) {
    NSArray<NSString*>* words = latin ? english : chinese;
    NSMutableArray<NSString*>* line = [NSMutableArray array];
    for (int i = 0; i < 9; ++i) {
      random = random * 1103515245u + 12345u;
      [line addObject:words[(random >> 16) % words.count]];
    }
    [[line componentsJoinedByString:latin ? @" " : @""] drawAtPoint:NSMakePoint(60, y) withAttributes:attributes];
  }
  [NSGraphicsContext restoreGraphicsState];
  CGContextFlush(ctx);
  CGContextRelease(ctx);
  return RecognizeHere(pixels.data(), width, height).error.empty();
}

bool WriteAll(int file, const void* data, size_t size) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  while (size > 0) {
    const ssize_t written = write(file, bytes, std::min<size_t>(size, 1 << 20));
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) return false;
    bytes += written;
    size -= static_cast<size_t>(written);
  }
  return true;
}

bool ReadAll(int file, void* data, size_t size) {
  auto* bytes = static_cast<uint8_t*>(data);
  while (size > 0) {
    const ssize_t got = read(file, bytes, std::min<size_t>(size, 1 << 20));
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) return false;
    bytes += got;
    size -= static_cast<size_t>(got);
  }
  return true;
}

std::string ToJson(const RecognizedText& text) {
  nlohmann::json lines = nlohmann::json::array();
  for (const OcrBlock& line : text.lines) {
    nlohmann::json characters = nlohmann::json::array();
    for (const OcrCharacter& c : line.characters) characters.push_back({c.text, c.x, c.w});
    lines.push_back({line.text, line.x, line.y, line.w, line.h, std::move(characters)});
  }
  return nlohmann::json{{"error", text.error}, {"lines", std::move(lines)}}
      .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool FromJson(const std::string& json, RecognizedText& text) {
  try {
    const auto root = nlohmann::json::parse(json);
    text.error = root.at("error").get<std::string>();
    for (const auto& from : root.at("lines")) {
      OcrBlock line;
      line.text = from.at(0).get<std::string>();
      line.x = from.at(1).get<double>();
      line.y = from.at(2).get<double>();
      line.w = from.at(3).get<double>();
      line.h = from.at(4).get<double>();
      for (const auto& c : from.at(5)) {
        line.characters.push_back({c.at(0).get<std::string>(), c.at(1).get<double>(), c.at(2).get<double>()});
      }
      text.lines.push_back(std::move(line));
    }
    return true;
  } catch (const nlohmann::json::exception&) {
    return false;
  }
}

// Starts this program again. The files are the other ends of its input and output.
int Launch(const std::vector<std::string>& arguments, int* input, int* output) {
  if (getenv(kInside)) return -1;
  char path[4096];
  uint32_t size = sizeof(path);
  if (_NSGetExecutablePath(path, &size) != 0) return -1;
  int in[2] = {-1, -1};
  int out[2] = {-1, -1};
  if (pipe(in) != 0) return -1;
  if (pipe(out) != 0) {
    close(in[0]);
    close(in[1]);
    return -1;
  }
  for (const int file : {in[0], in[1], out[0], out[1]}) fcntl(file, F_SETFD, FD_CLOEXEC);
  // The other side may be gone already; that is an error and no reason to end.
  fcntl(in[1], F_SETNOSIGPIPE, 1);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawnattr_t attributes;
  posix_spawnattr_init(&attributes);
  posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);

  std::vector<char*> argv = {path};
  for (const std::string& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
  argv.push_back(nullptr);
  std::string inside = std::string(kInside) + "=1";
  std::vector<char*> environment;
  for (char** variable = environ; *variable; ++variable) environment.push_back(*variable);
  environment.push_back(inside.data());
  environment.push_back(nullptr);
  pid_t process = -1;
  const int failure = posix_spawn(&process, path, &actions, &attributes, argv.data(), environment.data());
  posix_spawnattr_destroy(&attributes);
  posix_spawn_file_actions_destroy(&actions);
  close(in[0]);
  close(out[1]);
  if (failure != 0) {
    close(in[1]);
    close(out[0]);
    return -1;
  }
  *input = in[1];
  *output = out[0];
  return process;
}

int WaitFor(int process) {
  int status = 0;
  while (waitpid(process, &status, 0) < 0) {
    if (errno != EINTR) return -1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int ReadOnePicture(int answers) {
  // Done while the picture is still being chosen.
  TryOut(480, 120, 6, nil, nil);
  pollfd input{STDIN_FILENO, POLLIN, 0};
  if (poll(&input, 1, kIdleMilliseconds) <= 0) return 0;
  uint32_t header[3] = {};
  if (!ReadAll(STDIN_FILENO, header, sizeof(header)) || header[0] != kMagic) return 0;
  const int width = static_cast<int>(header[1]);
  const int height = static_cast<int>(header[2]);
  if (width <= 0 || height <= 0 || width > kLargestSide || height > kLargestSide) return 1;
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  if (!ReadAll(STDIN_FILENO, pixels.data(), pixels.size())) return 1;
  const std::string answer = ToJson(RecognizeHere(pixels.data(), width, height));
  return WriteAll(answers, answer.data(), answer.size()) ? 0 : 1;
}

}  // namespace

RecognizedText RecognizeHere(const uint8_t* rgba, int width, int height) {
  RecognizedText result;
  @autoreleasepool {
    CGImageRef image = MakeImage(rgba, width, height);
    if (!image) return {{}, "no picture"};
    const std::vector<OcrTile> tiles = SplitForOcr(width, height);
    const int side = std::max(width, tiles.front().height);
    if (tiles.size() == 1 && TooSmallToTry(LetterHeight(rgba, width, height), side) &&
        ReadSmallText(image, rgba, width, height, result.lines)) {
      CGImageRelease(image);
      return result;
    }
    std::vector<Part> parts;
    for (const OcrTile& tile : tiles) parts.push_back({{0, tile.top, width, tile.height}, 1.0});
    ReadParts(image, parts);
    for (size_t i = 0; i < tiles.size(); ++i) {
      const OcrTile& tile = tiles[i];
      if (result.error.empty()) result.error = parts[i].error;
      for (OcrBlock& line : parts[i].lines) {
        const double center = (line.y + line.h / 2.0) * height;
        // Otherwise the neighbouring part has it.
        if (center >= tile.own_top && center < tile.own_bottom) result.lines.push_back(std::move(line));
      }
    }
    // Either everything once more in larger pieces, or only what was overlooked.
    const bool small = TooSmallToTrust(result.lines, height, side);
    parts.clear();
    AddEnlarged(parts, small ? FindUnreadText(rgba, width, height, {}, 24)
                             : FindUnreadText(rgba, width, height, result.lines));
    ReadParts(image, parts);
    for (Part& part : parts) {
      if (small) ReplaceLines(result.lines, std::move(part.lines));
      else AddNewLines(result.lines, std::move(part.lines));
    }
    CGImageRelease(image);
  }
  // Text from most of a long picture is better than none.
  if (!result.lines.empty()) result.error.clear();
  return result;
}

Recognizer::Recognizer(int process, int input, int output)
    : process_(process), input_(input), output_(output) {}

std::shared_ptr<Recognizer> Recognizer::Start() {
  int input = -1;
  int output = -1;
  const int process = Launch({kArgument, "picture"}, &input, &output);
  if (process <= 0) return nullptr;
  return std::shared_ptr<Recognizer>(new Recognizer(process, input, output));
}

Recognizer::~Recognizer() {
  Stop();
  if (input_ >= 0) close(input_);
  close(output_);
  // Ends at once, but not in no time.
  std::thread([process = process_] { WaitFor(process); }).detach();
}

void Recognizer::Stop() {
  if (!stopped_.exchange(true)) kill(process_, SIGKILL);
}

bool Recognizer::Waiting() const {
  if (stopped_ || input_ < 0) return false;
  pollfd output{output_, POLLIN, 0};
  return poll(&output, 1, 0) == 0;  // it says nothing before it has got a picture
}

RecognizedText Recognizer::Recognize(const uint8_t* rgba, int width, int height) {
  if (input_ < 0 || !rgba || width <= 0 || height <= 0) return {{}, "no picture"};
  const uint32_t header[3] = {kMagic, static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
  const bool sent = WriteAll(input_, header, sizeof(header)) &&
                    WriteAll(input_, rgba, static_cast<size_t>(width) * height * 4);
  close(input_);
  input_ = -1;
  std::string answer;
  const CFTimeInterval begin = CACurrentMediaTime();
  while (sent) {
    pollfd output{output_, POLLIN, 0};
    const int ready = poll(&output, 1, 1000);
    if (CACurrentMediaTime() - begin > kLongestSeconds) break;
    if (ready == 0 || (ready < 0 && errno == EINTR)) continue;
    if (ready < 0) break;
    char part[64 * 1024];
    const ssize_t got = read(output_, part, sizeof(part));
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) break;
    answer.append(part, static_cast<size_t>(got));
  }
  RecognizedText result;
  if (stopped_) return {{}, "stopped"};
  if (!FromJson(answer, result)) return {{}, "no answer"};
  return result;
}

bool PrepareRecognizer(Preparation step) {
  int input = -1;
  int output = -1;
  const int process = Launch({kArgument, "prepare", kSteps[static_cast<int>(step)]}, &input, &output);
  if (process <= 0) return false;
  close(input);
  close(output);
  return WaitFor(process) == 0;
}

bool RunAsRecognizer(int argc, char** argv, int* exit_code) {
  if (argc < 3 || std::strcmp(argv[1], kArgument) != 0) return false;
  // Without YunDesk nobody is waiting any more.
  std::thread([parent = getppid()] {
    while (getppid() == parent) std::this_thread::sleep_for(std::chrono::seconds(1));
    _exit(1);
  }).detach();
  // Whatever the system prints must not get into the answer.
  const int answers = dup(STDOUT_FILENO);
  const int nowhere = open("/dev/null", O_WRONLY);
  if (nowhere >= 0) dup2(nowhere, STDOUT_FILENO);
  @autoreleasepool {
    const std::string task = argv[2];
    const std::string step = argc > 3 ? argv[3] : "";
    if (task == "picture") *exit_code = ReadOnePicture(answers);
    else if (step == kSteps[0]) *exit_code = TryOut(480, 120, 6, nil, nil) ? 0 : 1;
    else if (step == kSteps[1]) *exit_code = TryOut(2560, 1440, 120, nil, nil) ? 0 : 1;
    else if (step == kSteps[2]) *exit_code = TryOutPage(2560, 1440, 13.0, 16.25) ? 0 : 1;
    else if (step == kSteps[3]) *exit_code = TryOutPage(1000, 1400, 15.0, 18.75) ? 0 : 1;
    else if (step == kSteps[4]) *exit_code = TryOut(480, 120, 3, @"hi-IN", @"यह एक परीक्षण है") ? 0 : 1;
    else if (step == kSteps[5]) *exit_code = TryOut(480, 120, 3, @"ar-SA", @"هذا نص للاختبار") ? 0 : 1;
    else *exit_code = 1;
  }
  return true;
}

}  // namespace capture
}  // namespace crossdesk

#endif  // __APPLE__
