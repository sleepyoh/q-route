"""Q-Route's helper for a second monitor: record, save and choose farm routes. The mod works without it."""
import sys, time
from PySide6.QtCore import QPointF, QRectF, Qt, QTimer
from PySide6.QtGui import QColor, QPainter, QPen, QPolygonF
from PySide6.QtWidgets import (QApplication, QDialog, QDialogButtonBox, QHBoxLayout, QLabel, QLineEdit, QListWidget, QListWidgetItem,
                               QMessageBox, QPushButton, QSlider, QVBoxLayout, QWidget)
from files import Library, Route, find_game, length, parts, recorded, tidy, trim

STYLE = """
QWidget { background: #16181c; color: #d8dbe0; font-size: 14px; }
QListWidget, QLineEdit { background: #1e2126; border: 1px solid #30343b; border-radius: 6px; padding: 6px; }
QListWidget::item { padding: 8px; border-radius: 4px; } QListWidget::item:selected { background: #2b4a66; color: white; }
QPushButton { background: #2a2e35; border: 1px solid #3a3f48; border-radius: 6px; padding: 8px 14px; }
QPushButton:hover { background: #343a43; } QPushButton:disabled { color: #666b74; background: #1d2025; }
QPushButton:checked { background: #7a2b2b; border-color: #a34040; } QPushButton:focus { border-color: #6fb3e8; }
"""


class Preview(QWidget):
    """The walk drawn at the angle of the in-game map, each part behind a riftgate or door in a box of its own."""
    def __init__(self):
        super().__init__(); self.points = []; self.all = []; self.hint = ""; self.setMinimumSize(360, 260)

    def show_walk(self, points, everything=None, hint=""): self.points, self.all, self.hint = points, everything or points, hint; self.update()

    def paintEvent(self, _):
        p = QPainter(self); p.setRenderHint(QPainter.Antialiasing); p.fillRect(self.rect(), QColor("#101215"))
        boxes = parts(tidy(self.all))
        if not boxes: p.setPen(QColor("#8b919b")); p.drawText(self.rect().adjusted(20, 20, -20, -20), Qt.AlignCenter | Qt.TextWordWrap, self.hint); return
        columns = next(n for n in range(1, len(boxes) + 1) if n * n * self.height() >= len(boxes) * self.width() or n == len(boxes)) if self.width() < self.height() else -(-len(boxes) // max(1, round((len(boxes) * self.height() / self.width()) ** .5)))
        rows = -(-len(boxes) // columns); w, h = self.width() / columns, self.height() / rows
        turned = lambda q: QPointF(.643 * q.x - .766 * q.z, .766 * q.x + .643 * q.z)
        kept = parts(self.points); first = self.points[0] if self.points else None; last = self.points[-1] if self.points else None
        for i, box in enumerate(boxes):
            area = QRectF(i % columns * w + 6, i // columns * h + 6, w - 12, h - 12); p.setPen(QPen(QColor("#2a2e35"))); p.setBrush(Qt.NoBrush); p.drawRoundedRect(area, 6, 6)
            shape = QPolygonF([turned(q) for q in box]).boundingRect(); scale = min((area.width() - 40) / max(shape.width(), 20), (area.height() - 40) / max(shape.height(), 20))
            place = lambda q: area.center() + (turned(q) - shape.center()) * scale
            p.setPen(QPen(QColor("#3d434d"), 2)); p.drawPolyline([place(q) for q in box])
            for line in kept:
                if not line[0].time >= box[0].time or not line[-1].time <= box[-1].time or line[0].level not in {q.level for q in box}: continue
                p.setPen(QPen(QColor("#5ab8ff"), 2.5, Qt.SolidLine, Qt.RoundCap, Qt.RoundJoin)); p.drawPolyline([place(q) for q in line])
                for q, colour in ((first, "#6fd08c"), (last, "#ffd24d")):
                    if q is line[0] or q is line[-1]: p.setPen(Qt.NoPen); p.setBrush(QColor(colour)); p.drawEllipse(place(q), 5, 5); p.setBrush(Qt.NoBrush)
            if len(boxes) > 1: p.setPen(QColor("#8b919b")); p.drawText(area.adjusted(8, 6, -8, -6), Qt.AlignTop | Qt.AlignLeft, str(i + 1))


class Details(QDialog):
    """Name, note and, for a new route, where it begins and ends."""
    def __init__(self, parent, library, route, new):
        super().__init__(parent); self.library, self.route, self.whole = library, route, route.points; self.setWindowTitle("Save route" if new else "Edit route"); self.resize(620, 560)
        page = QVBoxLayout(self); self.name = QLineEdit(route.name); self.name.setPlaceholderText("Name, like Ugdenbog"); self.note = QLineEdit(route.note); self.note.setPlaceholderText("Note (optional)")
        self.preview = Preview(); self.text = QLabel(); self.why = QLabel(); self.why.setStyleSheet("color: #ff9b8a;")
        self.begin, self.end = QSlider(Qt.Horizontal), QSlider(Qt.Horizontal)
        for s in (self.begin, self.end): s.setRange(0, 1000)
        self.end.setValue(1000)
        for w in (self.name, self.note): page.addWidget(w)
        page.addWidget(self.preview, 1); page.addWidget(self.text)
        for label, s in (("Begin", self.begin), ("End", self.end)): row = QHBoxLayout(); t = QLabel(label); t.setFixedWidth(50); row.addWidget(t); row.addWidget(s); page.addLayout(row)
        page.addWidget(self.why); buttons = QDialogButtonBox(QDialogButtonBox.Save | QDialogButtonBox.Cancel); page.addWidget(buttons)
        buttons.accepted.connect(self.accept); buttons.rejected.connect(self.reject)
        self.begin.valueChanged.connect(lambda v: (self.end.setValue(max(self.end.value(), v + 5)), self.cut())); self.end.valueChanged.connect(lambda v: (self.begin.setValue(min(self.begin.value(), v - 5)), self.cut())); self.cut()

    def cut(self):
        total = length(self.whole); whole = self.begin.value() == 0 and self.end.value() == 1000
        self.points = self.whole if whole else trim(self.whole, total * self.begin.value() / 1000, total * self.end.value() / 1000)
        self.preview.show_walk(self.points, self.whole); self.text.setText(f"{length(self.points):.0f} m. Green is the start, yellow the end. Drag to cut off the way there or back.")

    def accept(self):
        old = (self.route.name, self.route.note, self.route.points)
        self.route.name, self.route.note, self.route.points = self.name.text(), self.note.text(), self.points
        try: self.library.store(self.route)
        except (ValueError, OSError) as e: self.route.name, self.route.note, self.route.points = old; self.why.setText(str(e)); return
        super().accept()


class Window(QWidget):
    def __init__(self, library):
        super().__init__(); self.library, self.since, self.live, self.run, self.done = library, None, None, library.run(), []
        self.setWindowTitle("Grim Dawn Q-Route"); self.resize(920, 600); page = QVBoxLayout(self)
        self.state = QLabel(); self.state.setStyleSheet("font-size: 16px;"); self.mode = QPushButton("Farm mode"); self.mode.clicked.connect(self.switch)
        top = QHBoxLayout(); top.addWidget(self.state, 1); top.addWidget(self.mode); page.addLayout(top)
        middle = QHBoxLayout(); left = QVBoxLayout(); self.list = QListWidget(); self.list.currentRowChanged.connect(self.pick); self.list.itemDoubleClicked.connect(lambda _: self.use()); left.addWidget(self.list, 1); self.list.itemChanged.connect(self.tick_route); self.plan = QLabel(); self.plan.setWordWrap(True); self.plan.setStyleSheet("color: #8b919b; font-size: 12px;"); left.addWidget(self.plan); middle.addLayout(left, 2)
        right = QVBoxLayout(); self.preview = Preview(); self.about = QLabel(); self.about.setWordWrap(True); right.addWidget(self.preview, 1); right.addWidget(self.about); row = QHBoxLayout()
        self.go, self.edit, self.remove = QPushButton("Use in game"), QPushButton("Edit"), QPushButton("Delete")
        for b, f in ((self.go, self.use), (self.edit, self.change), (self.remove, self.drop)): b.clicked.connect(f); row.addWidget(b)
        right.addLayout(row); middle.addLayout(right, 3); page.addLayout(middle, 1)
        self.record, self.last = QPushButton("Record"), QPushButton("Forgot to record?")
        self.record.setCheckable(True); self.record.clicked.connect(self.toggle)
        self.record.setToolTip("Start, walk the route in the game, then stop."); self.last.setToolTip("Save what you walked since you loaded in: the yellow line on the map.")
        self.last.setFlat(True); self.last.setStyleSheet("QPushButton { background: transparent; border: none; color: #8b919b; font-size: 12px; } QPushButton:hover { color: #d8dbe0; text-decoration: underline; }")
        self.last.clicked.connect(lambda: self.keep(self.library.walk()))
        bottom = QHBoxLayout(); bottom.addWidget(self.record, 1); bottom.addWidget(self.last)
        page.addLayout(bottom); self.library.sync(); self.fill(); self.timer = QTimer(self); self.timer.timeout.connect(self.tick); self.timer.start(1000); self.tick()

    def chosen(self): i = self.list.currentRow(); return self.routes[i] if 0 <= i < len(self.routes) else None

    def fill(self, name=None):
        name = name or (r.name if (r := self.chosen()) else None) if hasattr(self, "routes") else name
        self.routes = self.library.routes(); self.list.blockSignals(True); self.list.clear(); self.run = [n for n in self.run if any(r.name == n for r in self.routes)]
        for r in self.routes: item = QListWidgetItem(); item.setFlags(item.flags() | Qt.ItemIsUserCheckable); self.list.addItem(item)
        self.label(); self.library.set_run(self.run)
        self.list.setCurrentRow(next((i for i, r in enumerate(self.routes) if r.name == name), 0 if self.routes else -1)); self.list.blockSignals(False); self.pick()

    def label(self):
        """The ticked routes are the run, numbered in the order they were ticked."""
        blocked = self.list.blockSignals(True)
        for i, r in enumerate(self.routes):
            picked = r.name in self.run; number = f"{self.run.index(r.name) + 1}.  " if picked else ""; done = "   ✓ done" if picked and r.name in self.done else ""
            self.list.item(i).setCheckState(Qt.Checked if picked else Qt.Unchecked); self.list.item(i).setText(f"{number}{r.name}   {length(r.points):.0f} m{done}")
        self.list.blockSignals(blocked)
        self.plan.setText(f"Run of {len(self.run)}: the game shows the next one. Take its riftgate whenever you are done, or the gate of any other in the run. Done ones are marked until you load in again." if len(self.run) > 1 else "Tick two or more routes to do them in one run.")

    def tick_route(self, item):
        name = self.routes[self.list.row(item)].name; on = item.checkState() == Qt.Checked
        if on == (name in self.run): return
        self.run = self.run + [name] if on else [n for n in self.run if n != name]; self.label(); self.library.set_run(self.run)

    def pick(self, _=0):
        r = self.chosen(); n = len(parts(r.points)) if r else 0
        self.preview.show_walk(r.points if r else [], hint="No routes yet. Press Record and walk one in the game, or use “Forgot to record?” after a good run.")
        self.about.setText(" · ".join(x for x in (f"{n} parts, through riftgates or doors" if n > 1 else "", r.note) if x) if r else "")
        for b in (self.edit, self.remove): b.setEnabled(r is not None)
        self.go.setEnabled(r is not None and self.live is not None)

    def tick(self):
        self.live = self.library.status(); s = self.live or {}; farm = s.get("mode") == "farm"
        done = [n for n in s.get("done", "").split("\t") if n]
        if done != self.done: self.done = done; self.label()
        text = "Grim Dawn was not found" if not self.library.game else "Game not running" if self.live is None else f"Farming: {s.get('route') or 'no route yet'}" if farm else "Achievement mode" if s.get("mode") == "achievement" else "Ascendant achievements" if s.get("mode") == "ascendant" else "Quest mode"
        if self.since is not None: text += f"   Recording {int(time.time() - self.since) // 60}:{int(time.time() - self.since) % 60:02d}"
        self.state.setText(text); self.mode.setText("Back to quests" if farm else "Farm mode"); self.mode.setEnabled(self.live is not None)
        self.record.setEnabled(self.since is not None or self.live is not None); self.go.setEnabled(self.chosen() is not None and self.live is not None)

    def switch(self): self.library.ask("mode", "quest" if (self.live or {}).get("mode") == "farm" else "farm")
    def use(self):
        if self.chosen() and self.live is not None: self.library.ask("route", self.chosen().name)

    def toggle(self, on):
        if on: self.since = int(time.time()); self.record.setText("Stop recording"); self.tick(); return
        # The mod writes the walk down every few seconds, so give the last steps time to arrive.
        since, until, self.since = self.since, int(time.time()), None; self.record.setText("Saving…"); self.record.setEnabled(False)
        QTimer.singleShot(5000, lambda: self.finish(since, until))

    def finish(self, since, until):
        self.record.setText("Record"); self.tick(); self.keep(recorded(self.library.walk(before=True) + self.library.walk(), since, until))

    def keep(self, points):
        points = tidy(points)
        if length(points) < 5: QMessageBox.information(self, "Nothing walked", "There is no walk to save. The game has to run with this version of Q-Route."); return
        route = Route("", points); self.dialog = Details(self, self.library, route, True)
        self.dialog.accepted.connect(lambda: self.fill(route.name)); self.dialog.open()

    def change(self):
        route = self.chosen(); before = route.name; self.dialog = Details(self, self.library, route, False)
        def saved(): self.run = [route.name if n == before else n for n in self.run]; self.fill(route.name)
        self.dialog.accepted.connect(saved); self.dialog.open()

    def drop(self):
        r = self.chosen()
        if QMessageBox.question(self, "Delete route", f"Delete “{r.name}”?") == QMessageBox.Yes: self.library.delete(r); self.fill()


if __name__ == "__main__":
    app = QApplication(sys.argv); app.setApplicationName("Grim Dawn Q-Route"); app.setDesktopFileName("qroute"); app.setStyleSheet(STYLE)
    window = Window(Library(game=find_game())); window.show(); sys.exit(app.exec())
