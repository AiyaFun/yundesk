#ifndef CROSSDESK_DISPLAY_MERGE_CHOICE_H_
#define CROSSDESK_DISPLAY_MERGE_CHOICE_H_

#include <optional>
#include <string>
#include <utility>

namespace crossdesk {

// Decides whether a host with several displays shows them as one. Phones get
// that by themselves; a desktop controller asks for it. The latest request
// wins and lasts until its controller disconnects.
class DisplayMergeChoice {
 public:
  struct Request {
    std::string controller;
    bool merged = false;
  };

  void Choose(std::string controller, bool merged) {
    request_ = Request{std::move(controller), merged};
    unanswered_ = true;
  }
  void Disconnected(const std::string& controller) {
    if (request_ && request_->controller == controller) Clear();
  }
  bool Wanted(bool has_mobile, bool has_desktop) const {
    return request_ ? request_->merged : has_mobile && !has_desktop;
  }
  // The request which still needs an answer, once. A host that cannot comply
  // forgets it instead of trying again on every tick.
  std::optional<Request> TakeUnanswered(bool merged_now) {
    if (!unanswered_) return std::nullopt;
    const auto request = request_;
    unanswered_ = false;
    if (request->merged != merged_now) Clear();
    return request;
  }

 private:
  void Clear() {
    request_.reset();
    unanswered_ = false;
  }

  std::optional<Request> request_;
  bool unanswered_ = false;
};

}  // namespace crossdesk

#endif  // CROSSDESK_DISPLAY_MERGE_CHOICE_H_
