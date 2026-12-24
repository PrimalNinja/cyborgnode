' NODE: ask Cyborg Node's hypervisor. A CyborgOS command (NTC BASIC, platform cyborgos).
'   NODE                 the environments: id, kind, state, network, console
'   NODE NEW             a new client from nothing (the next whole number)
'   NODE DUP id          a duplicate of that one: a full copy, keys and all (id.nC)
'   NODE LIKE id         a like version of that one: a fresh start, no keys (id.nL)
'   NODE GO id           the console to that one (Esc twice comes back to 0)
'   NODE KILL id         end that one
'   NODE NET id ON|OFF   give that one the network, or take it back
' The command only carries its line to the vCPC and prints the answer: the line goes out of
' port #CE a character at a time, a 0 ends it, and the answer is read back from the same
' port up to its 0. The vCPC asks the hypervisor, which serves the control vCPC (0) and
' refuses every other: there the answer is a refusal, and NODE ends as any command does.
' A vCPC that is not inside Cyborg Node (or a real machine) answers nothing at that port.
Option Explicit
Dim a As String Max 120
Dim i As Integer, c As Integer, n As Integer

a = Trim$(System.CommandLine())
Out &00CE, 1
If Inp(&00CE) <> 78 Then Print "NODE: this is not a Cyborg Node" : End
For i = 1 To Len(a)
  Out &00CE, Asc(Mid$(a, i, 1))
Next
Out &00CE, 0
n = 0
Do While n < 4000
  c = Inp(&00CE)
  If c = 0 Then Exit Do
  If c = 10 Then
    Print
  Else
    Print Chr$(c);
  End If
  n = n + 1
Loop
End
