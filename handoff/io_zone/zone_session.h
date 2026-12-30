#pragma once

/// Une lecture ou une écriture d'une entrée de la Zone Control Atlantic par le transport de données io.
/// Machine à états pure : ni radio, ni ESPHome, testée sur la machine hôte (tests/test_io_zone_session.py).
///
/// Lecture : 0x46 objet 0x1001 (préparation, réponse vide), 0x46 objet 0x1002, blocs 0x4A décomptés, fermeture.
/// Écriture : 0x48 objet 0x1001, un bloc 0x4A portant la valeur, fermeture.
/// Toute session acceptée par l'appareil est fermée, quoi qu'il arrive entre-temps.

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace esphome {
namespace io_zone {

struct Request {
  uint8_t cmd{0};
  std::vector<uint8_t> data;
};

/// Une entrée que la carte a le droit d'écrire, et les valeurs (gros-boutiste) qu'elle y accepte.
struct WritableEntry {
  uint16_t offset;
  uint8_t length;
  uint32_t min;
  uint32_t max;
};

enum class Outcome : uint8_t { OK, EMPTY, DECLINED, NO_ANSWER, INCOMPLETE, TOO_LONG, ABORTED };

inline const char *outcome_name(Outcome outcome) {
  switch (outcome) {
    case Outcome::OK:
      return "ok";
    case Outcome::EMPTY:
      return "empty";
    case Outcome::DECLINED:
      return "declined";
    case Outcome::NO_ANSWER:
      return "no_answer";
    case Outcome::INCOMPLETE:
      return "incomplete";
    case Outcome::TOO_LONG:
      return "too_long";
    case Outcome::ABORTED:
      return "aborted";
  }
  return "unknown";
}

/// Vrai si `value` peut être écrite à `offset` d'après la liste blanche.
inline bool write_allowed(const std::vector<WritableEntry> &entries, uint16_t offset,
                          const std::vector<uint8_t> &value) {
  if (value.empty() || value.size() > sizeof(uint32_t))
    return false;
  uint32_t number = 0;
  for (const uint8_t byte : value)
    number = number << 8 | byte;
  for (const WritableEntry &entry : entries) {
    if (entry.offset == offset && entry.length == value.size() && number >= entry.min && number <= entry.max)
      return true;
  }
  return false;
}

class ZoneSession {
 public:
  static constexpr uint8_t CMD_OPEN_READ = 0x46;
  static constexpr uint8_t CMD_OPEN_WRITE = 0x48;
  static constexpr uint8_t CMD_BLOCK = 0x4A;
  static constexpr uint8_t CMD_BLOCK_RESP = 0x4B;
  static constexpr size_t BLOCK_SIZE = 18;
  static constexpr size_t MAX_LENGTH = 16 * BLOCK_SIZE;
  /// La TaHoma laisse ~400 ms entre la préparation et la lecture ; les thermostats enchaînent en ~30 ms.
  static constexpr uint32_t PREPARE_GAP_MS = 450;
  static constexpr uint32_t STEP_GAP_MS = 60;

  static ZoneSession read(uint16_t offset) { return ZoneSession(offset, {}, Phase::PREPARE); }
  static ZoneSession write(uint16_t offset, std::vector<uint8_t> value) {
    return ZoneSession(offset, std::move(value), Phase::WRITE_OPEN);
  }

  /// La prochaine requête à envoyer ; faux quand la session est finie.
  bool next(Request &request) const {
    switch (this->phase_) {
      case Phase::PREPARE:
        request = this->open_request_(CMD_OPEN_READ, ORIGINATOR_READ, OBJECT_PREPARE, 0);
        return true;
      case Phase::READ_OPEN:
        request = this->open_request_(CMD_OPEN_READ, ORIGINATOR_READ, OBJECT_DATA, 0);
        return true;
      case Phase::WRITE_OPEN:
        request = this->open_request_(CMD_OPEN_WRITE, ORIGINATOR_WRITE, OBJECT_PREPARE, this->value_.size());
        return true;
      case Phase::READ_BLOCK:
        request = this->block_request_(this->chunk_);
        return true;
      case Phase::WRITE_BLOCK:
        request = this->block_request_(1);
        request.data.insert(request.data.end(), this->value_.begin(), this->value_.end());
        return true;
      case Phase::CLOSE:
        request = this->block_request_(0);
        return true;
      case Phase::DONE:
        return false;
    }
    return false;
  }

  /// La réponse à la dernière requête ; `data` nul quand l'appareil s'est tu.
  void on_answer(uint8_t cmd, const uint8_t *data, size_t length) {
    switch (this->phase_) {
      case Phase::PREPARE:
      case Phase::READ_OPEN:
      case Phase::WRITE_OPEN:
        this->on_open_answer_(cmd, data, length);
        break;
      case Phase::READ_BLOCK:
        this->on_read_block_(cmd, data, length);
        break;
      case Phase::WRITE_BLOCK:
        // L'accusé répète poignée et numéro de bloc, sans donnée.
        this->close_(this->echoes_(cmd, data, length, 1) && length == ECHO_SIZE ? Outcome::OK : Outcome::INCOMPLETE);
        break;
      case Phase::CLOSE:
        this->phase_ = Phase::DONE;
        break;
      case Phase::DONE:
        break;
    }
  }

  /// Arrête là ; une session que l'appareil a acceptée passe d'abord par la fermeture.
  void abandon() {
    switch (this->phase_) {
      case Phase::READ_BLOCK:
      case Phase::WRITE_BLOCK:
        this->close_(Outcome::ABORTED);
        break;
      case Phase::PREPARE:
      case Phase::READ_OPEN:
      case Phase::WRITE_OPEN:
        this->finish_(Outcome::ABORTED);
        break;
      case Phase::CLOSE:
      case Phase::DONE:
        break;
    }
  }

  uint32_t gap_ms() const { return this->phase_ == Phase::READ_OPEN ? PREPARE_GAP_MS : STEP_GAP_MS; }
  bool done() const { return this->phase_ == Phase::DONE; }
  Outcome outcome() const { return this->outcome_; }
  uint8_t status() const { return this->status_; }
  const std::vector<uint8_t> &value() const { return this->value_; }
  uint16_t offset() const { return this->offset_; }

 private:
  enum class Phase : uint8_t { PREPARE, READ_OPEN, WRITE_OPEN, READ_BLOCK, WRITE_BLOCK, CLOSE, DONE };
  static constexpr uint8_t ORIGINATOR_READ = 0x08;
  static constexpr uint8_t ORIGINATOR_WRITE = 0x01;
  static constexpr uint8_t OBJECT_CLASS = 0x0C;
  static constexpr uint16_t OBJECT_PREPARE = 0x1001;
  static constexpr uint16_t OBJECT_DATA = 0x1002;
  static constexpr uint8_t STATUS_ADAPTED = 1;
  static constexpr uint8_t STATUS_NOTHING_TO_READ = 7;
  static constexpr size_t ECHO_SIZE = 3;
  static constexpr uint8_t HANDLE_MASK = 0x7F;  // le bit de poids fort ne fait pas partie de la poignée

  ZoneSession(uint16_t offset, std::vector<uint8_t> value, Phase phase)
      : offset_(offset), value_(std::move(value)), phase_(phase) {}

  Request open_request_(uint8_t cmd, uint8_t originator, uint16_t object, size_t length) const {
    return {cmd,
            {originator, OBJECT_CLASS, 0x00, static_cast<uint8_t>(object >> 8), static_cast<uint8_t>(object),
             static_cast<uint8_t>(this->offset_ >> 8), static_cast<uint8_t>(this->offset_), 0x00,
             static_cast<uint8_t>(length)}};
  }
  Request block_request_(uint16_t chunk) const {
    return {CMD_BLOCK, {this->handle_, static_cast<uint8_t>(chunk >> 8), static_cast<uint8_t>(chunk)}};
  }
  bool echoes_(uint8_t cmd, const uint8_t *data, size_t length, uint16_t chunk) const {
    return data != nullptr && cmd == CMD_BLOCK_RESP && length >= ECHO_SIZE && ((data[0] ^ this->handle_) & HANDLE_MASK) == 0 &&
           (data[1] << 8 | data[2]) == chunk;
  }
  void close_(Outcome outcome) {
    this->outcome_ = outcome;
    this->phase_ = Phase::CLOSE;
  }
  void finish_(Outcome outcome) {
    this->outcome_ = outcome;
    this->phase_ = Phase::DONE;
  }

  void on_open_answer_(uint8_t cmd, const uint8_t *data, size_t length) {
    const bool writing = this->phase_ == Phase::WRITE_OPEN;
    const uint8_t expected = (writing ? CMD_OPEN_WRITE : CMD_OPEN_READ) + 1;
    const bool answered = data != nullptr && cmd == expected && length == 4;
    const uint16_t size = answered ? data[2] << 8 | data[3] : 0;
    this->status_ = answered ? data[1] : 0xFF;
    const bool accepted = answered && this->status_ <= STATUS_ADAPTED;
    if (accepted)
      this->handle_ = data[0];
    if (writing) {
      this->on_write_open_(data != nullptr, accepted, size);
    } else if (accepted && size > MAX_LENGTH) {
      this->close_(Outcome::TOO_LONG);
    } else if (accepted && size > 0) {
      this->expected_ = size;
      this->chunk_ = (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
      this->phase_ = Phase::READ_BLOCK;
    } else if (this->phase_ == Phase::PREPARE) {
      this->phase_ = Phase::READ_OPEN;  // la préparation répond vide : c'est le cas normal
    } else if (data == nullptr) {
      this->finish_(Outcome::NO_ANSWER);
    } else {
      this->finish_(accepted || this->status_ == STATUS_NOTHING_TO_READ ? Outcome::EMPTY : Outcome::DECLINED);
    }
  }

  void on_write_open_(bool answered, bool accepted, uint16_t size) {
    if (!accepted) {
      this->finish_(answered ? Outcome::DECLINED : Outcome::NO_ANSWER);
    } else if (size != this->value_.size()) {
      this->close_(Outcome::DECLINED);  // une autre longueur : l'appareil ne parle pas de cette entrée
    } else {
      this->phase_ = Phase::WRITE_BLOCK;
    }
  }

  void on_read_block_(uint8_t cmd, const uint8_t *data, size_t length) {
    if (!this->echoes_(cmd, data, length, this->chunk_)) {
      this->close_(Outcome::INCOMPLETE);
      return;
    }
    this->value_.insert(this->value_.end(), data + ECHO_SIZE, data + length);
    if (--this->chunk_ == 0)
      this->close_(this->value_.size() == this->expected_ ? Outcome::OK : Outcome::INCOMPLETE);
  }

  uint16_t offset_;
  std::vector<uint8_t> value_;
  Phase phase_;
  Outcome outcome_{Outcome::ABORTED};
  uint8_t status_{0xFF};
  uint8_t handle_{0};
  uint16_t chunk_{0};
  uint16_t expected_{0};
};

}  // namespace io_zone
}  // namespace esphome
