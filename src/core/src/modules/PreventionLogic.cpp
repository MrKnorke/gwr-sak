#include "PreventionLogic.h"

#include <algorithm>
#include <cmath>

namespace gwr::prevention {

namespace {

// Armor from skills stacks only up to +25; a single skill above that still counts in full (the highest one).
float ArmorSum(std::span<const Layer> layers)
{
    float sum = 0, top = 0;
    for (const auto& l : layers) {
        if (l.kind != Kind::Armor || l.value <= 0) continue;
        sum += l.value;
        top = std::max(top, l.value);
    }
    return std::max(std::min(sum, kArmorStackCap), top);
}

float ArmorShare(std::span<const Layer> layers)
{
    float sum = 0;
    for (const auto& l : layers) {
        if (l.kind == Kind::Armor && l.value > 0) sum += l.value;
    }
    return sum;
}

// Smallest cap in Health and the index of the layer that sets it, or -1.
int TightestCap(std::span<const Layer> layers, float max_hp, float& cap)
{
    int index = -1;
    for (size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].kind != Kind::Cap) continue;
        const float c = layers[i].value * max_hp;
        if (index < 0 || c < cap) {
            cap = c;
            index = static_cast<int>(i);
        }
    }
    return index;
}

// Damage after every layer except the caps.
float BeforeCap(float raw, bool armor_applies, std::span<const Layer> layers)
{
    float v = raw;
    if (const float armor = ArmorSum(layers); armor_applies && armor > 0) v *= std::exp2(-armor / 40.0f);
    for (const auto& l : layers) {
        if (l.kind == Kind::Percent) v *= 1.0f - std::clamp(l.value, 0.0f, 0.95f);
    }
    for (const auto& l : layers) {
        if (l.kind == Kind::Redirect) v /= 2.0f;
    }
    for (const auto& l : layers) {
        if (l.kind == Kind::Flat) v = std::max(0.0f, v - l.value);
    }
    return v;
}

}

float Mitigate(float raw, float max_hp, bool armor_applies, std::span<const Layer> layers)
{
    float v = BeforeCap(raw, armor_applies, layers);
    float cap = 0;
    if (TightestCap(layers, max_hp, cap) >= 0) v = std::min(v, cap);
    return v;
}

Result Unmitigate(float observed, float max_hp, bool armor_applies, std::span<const Layer> layers, std::optional<float> estimate)
{
    Result r;
    r.prevented.assign(layers.size(), 0.0f);
    float v = std::max(0.0f, observed);

    // Cap: a hit at the cap may have been bigger. How much bigger only the attacker's usual damage can tell.
    float cap = 0;
    if (const int i = TightestCap(layers, max_hp, cap); i >= 0 && v >= cap - std::max(1.0f, cap * 0.01f)) {
        r.capped = true;
        if (estimate) {
            const float uncapped = BeforeCap(*estimate, armor_applies, layers);
            if (uncapped > v) {
                r.prevented[static_cast<size_t>(i)] = uncapped - v;
                v = uncapped;
                r.estimated = true;
            }
        }
    }
    // Flat: the hit came through, so each reduction applied in full.
    for (size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].kind != Kind::Flat || layers[i].value <= 0) continue;
        r.prevented[i] = layers[i].value;
        v += layers[i].value;
    }
    // Redirect: the other half went to the caster, minus the caster's reduction.
    for (size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].kind != Kind::Redirect) continue;
        r.prevented[i] = std::min(v, std::max(0.0f, layers[i].value));
        v *= 2.0f;
    }
    for (size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].kind != Kind::Percent) continue;
        const float before = v / (1.0f - std::clamp(layers[i].value, 0.0f, 0.95f));
        r.prevented[i] = before - v;
        v = before;
    }
    // Armor: one combined factor (stacking capped), shared by the layers in proportion to their armor.
    if (const float armor = ArmorSum(layers); armor_applies && armor > 0) {
        const float before = v * std::exp2(armor / 40.0f);
        const float share = ArmorShare(layers);
        for (size_t i = 0; i < layers.size(); ++i) {
            if (layers[i].kind == Kind::Armor && layers[i].value > 0) r.prevented[i] = (before - v) * layers[i].value / share;
        }
        v = before;
    }
    r.raw = v;
    return r;
}

}
