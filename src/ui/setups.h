// Named saved setups for a tab: one JSON file per name in settings/<folder>.
#pragma once
#include "json.hpp"
#include <functional>
#include <string>
#include <vector>

namespace ohrp::ui {

class SetupStore {
public:
    explicit SetupStore(std::string folder, std::string hint) : folder_(std::move(folder)), hint_(std::move(hint)) {}
    // Draws "Save as" and "Recall" rows. get() returns the tab's settings; set() applies loaded ones.
    void draw(const std::function<nlohmann::json()>& get, const std::function<void(const nlohmann::json&)>& set);
private:
    std::string folder_, hint_, sel_, msg_;
    char name_[64] = "";
    std::vector<std::string> names_;
    bool listed_ = false;
    std::string dir();
    void refresh(const std::string& sel = "");
};

} // namespace ohrp::ui
