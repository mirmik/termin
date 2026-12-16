"""Dialog flow for inspection and explicit repair of unresolved scene overrides."""

from __future__ import annotations

from typing import TYPE_CHECKING

from termin.base import log

from .scene_override_repair import OverrideRepair, describe_issue

if TYPE_CHECKING:
    from .scene_file_controller import SceneFileController


class OverrideReview:
    def __init__(self, controller: SceneFileController, dialogs, push):
        self.controller = controller
        self.dialogs = dialogs
        self.push = push
        self.session = controller.editing
        self.view = self.session.view if self.session else None

    def show(self):
        if self.session is None or not self.session.diagnostics:
            self.dialogs.show_choice(
                "Unapplied Overrides", "No unapplied overrides." if self.session else "Open a derived scene first.",
                ["Close"], lambda _: None, cancel="Close",
            )
            return
        issues = tuple(self.session.diagnostics)
        self.dialogs.show_list_choice(
            title=f"Unapplied Overrides ({len(issues)})",
            message="Select an override to inspect it. Only entries in the open scene can be changed.",
            items=[describe_issue(self.session, issue) for issue in issues],
            confirm="Inspect",
            on_result=lambda index: self._run(index, lambda: self._inspect(issues[index])),
        )

    def _run(self, choice, action):
        if choice is None or choice == "Cancel":
            return
        try:
            if self.controller.editing is not self.session or self.session.view is not self.view:
                raise ValueError("The scene changed. Review the current unapplied overrides again.")
            action()
        except Exception as error:
            log.exception("[SceneOverrides] Could not resolve an unapplied override")
            self.dialogs.show_error("Cannot edit override", str(error))

    def _inspect(self, issue):
        details = describe_issue(self.session, issue)
        if issue.source != str(self.session.document.path):
            self.dialogs.show_review(
                title="Inherited Override", message="Open the owning scene to change this entry.",
                details=details, choices=["Close"], on_result=lambda _: None, cancel="Close",
            )
            return
        repair = OverrideRepair(self.session, issue)
        targets = repair.targets()
        choices = ["Rebind..."] if targets else []
        message = "Rebind to a compatible target or remove the entry." if targets else "No compatible target is available."
        if repair.saved_value:
            details += f"\n{repair.saved_value}"
        details += f"\n\n{repair.removal_message} You can undo this action."

        def act(choice):
            if choice == "Remove":
                self.push(repair.remove_action())
            elif choice == "Rebind...":
                prompt = f"Choose a new target for {issue.address.field} in the open layer."
                if any(target.related_fields for target in targets):
                    prompt += " Fields sharing a replacement component ID will be rebound together as shown."
                elif repair.orphan:
                    prompt = "Choose a new parent. The entire branch keeps its local pose."
                self.dialogs.show_list_choice(
                    title="Rebind Override",
                    message=prompt,
                    items=[repair.target_label(target) for target in targets],
                    confirm="Rebind",
                    on_result=lambda i: self._run(i, lambda: self.push(repair.rebind_action(targets[i]))),
                )

        self.dialogs.show_review(
            title="Unapplied Override", message=message, details=details, choices=[*choices, "Remove", "Cancel"],
            cancel="Cancel", on_result=lambda choice: self._run(choice, lambda: act(choice)),
        )
