' A coil that is on at a low level must reach the table (core.vbs, SolOnAboveZero).
'   vbs_check --run --host=<scripts folder> sol_on_above_zero.vbs
' Rush LE (Stern, VPMU) sets UseVPMModSol = 2 and never asks for levels, so a coil that is on arrives as 1 of 255.
' Below half counts as off, and its ball trough never released a ball. Its script lists such coils in
' SolOnAboveZero, as VPX 10.9's core.vbs reads them.
Const UseSolenoids = 1, UseLamps = 0, UseGI = 0, UsePdbLeds = 0, UseVPMModSol = 2
ExecuteGlobal GetTextFile("core.vbs")

Class cFakeController
	Public Coil, Level
	Public Property Get ChangedSolenoids
		Dim c(0, 1) : c(0, 0) = Coil : c(0, 1) = Level
		ChangedSolenoids = c
	End Property
End Class
Dim Fake : Set Fake = New cFakeController : Set Controller = Fake

Dim Log : Log = ""
Sub Listed(e) : Log = Log & "listed=" & CStr(CBool(e)) & " " : End Sub
Sub Plain(e) : Log = Log & "plain=" & CStr(CBool(e)) & " " : End Sub
On Error Resume Next	' as the script patcher puts before a table's first SolCallback
SolCallback(1) = "Listed"
SolOnAboveZero(1) = True
SolCallback(2) = "Plain"
On Error Goto 0

Sub Send(coil, level, want, what)
	Log = "" : Fake.Coil = coil : Fake.Level = level
	PinMAMETimer_Timer
	If Trim(Log) <> want Then Err.Raise 1000, "core.vbs", what & ": got '" & Trim(Log) & "', want '" & want & "'"
End Sub
Send 1, 1, "listed=True", "a listed coil at 1 of 255 is on"
Send 1, 90, "", "still on at 90"
Send 1, 0, "listed=False", "a listed coil at 0 is off"
Send 2, 1, "", "a coil not listed stays off below half"
Send 2, 200, "plain=True", "a coil not listed is on above half"
Send 2, 90, "plain=False", "a coil not listed is off below half"
